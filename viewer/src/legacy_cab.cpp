// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "legacy_cab.hpp"

#include <glm/geometric.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include <iostream>

#ifdef OPENRTS_HAS_GLFW
#include <GLFW/glfw3.h>
#endif
#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#endif

#include "key_layout.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

std::string lower(std::string_view s) {
    std::string r(s);
    for (auto& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

} // namespace

CabKey parse_cab_key(std::string_view text) {
    CabKey out;
#ifdef OPENRTS_HAS_GLFW
    std::string t = lower(text);
    // Modifiers: "shift+", "ctrl+" (and the "shiht+" some cabs carry).
    for (;;) {
        if (t.rfind("shift+", 0) == 0 || t.rfind("shiht+", 0) == 0) {
            out.shift = true;
            t.erase(0, 6);
        } else if (t.rfind("ctrl+", 0) == 0) {
            out.ctrl = true;
            t.erase(0, 5);
        } else {
            break;
        }
    }
    if (t == "space") {
        out.key = GLFW_KEY_SPACE;
    } else if (t.size() == 1) {
        const char c = t[0];
        if (c >= 'a' && c <= 'z') out.key = GLFW_KEY_A + (c - 'a');
        else if (c >= '0' && c <= '9') out.key = GLFW_KEY_0 + (c - '0');
        else if (c == '\'') out.key = GLFW_KEY_APOSTROPHE;
        else if (c == ';') out.key = GLFW_KEY_SEMICOLON;
        else if (c == '[') out.key = GLFW_KEY_LEFT_BRACKET;
        else if (c == ']') out.key = GLFW_KEY_RIGHT_BRACKET;
        else if (c == '/') out.key = GLFW_KEY_SLASH;
        else if (c == '\\') out.key = GLFW_KEY_BACKSLASH;
        else if (c == ',') out.key = GLFW_KEY_COMMA;
        else if (c == '.') out.key = GLFW_KEY_PERIOD;
        else if (c == '-') out.key = GLFW_KEY_MINUS;
        else if (c == '=') out.key = GLFW_KEY_EQUAL;
        else if (c == '`') out.key = GLFW_KEY_GRAVE_ACCENT;
        // "<" and ">" (the handbrakes' wheels) are the keys they are on, as
        // RTS reads them: "," and "." without Shift (testers 2026-11-27:
        // Shift+, asked here, the wheel never turned by its keys).
        else if (c == '<') out.key = GLFW_KEY_COMMA;
        else if (c == '>') out.key = GLFW_KEY_PERIOD;
    }
#else
    (void)text;
#endif
    return out;
}

namespace {

// The DLL side's log beside the settings (dllhost.log): what the cab's
// consist did, for a GUI program whose stderr goes nowhere.
void cab_log(const std::string& text) {
    wchar_t local[MAX_PATH * 2]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, static_cast<DWORD>(sizeof(local) / sizeof(local[0])));
    std::filesystem::path directory =
        length > 0 && length < sizeof(local) / sizeof(local[0]) ? std::filesystem::path(local) : std::filesystem::temp_directory_path();
    directory /= L"openRTS";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    std::ofstream out(directory / L"dllhost.log", std::ios::app);
    if (out) out << text << '\n';
}

} // namespace

std::unique_ptr<LegacyCab> LegacyCab::attach(const core::Vfs& vfs, const std::vector<LegacyCarRef>& cars,
                                             simulation::Train& train, std::string& status, const int start_state,
                                             const core::VirtualPath* route, const bool fresh) {
    auto driver = trainplugin::LegacyDriver::attach(vfs, cars, train, status, start_state, route, fresh);
    if (!driver) return nullptr;
    std::unique_ptr<LegacyCab> cab(new LegacyCab());
    cab->driver_ = std::move(driver);
    cab->bind_keys(cab->driver_->consist().player());
    cab->take_log();
    return cab;
}

void LegacyCab::bind_keys(const std::size_t car) {
    bindings_.clear();
    const auto* sd = cab_of(car);
    if (!sd) return;
    for (const auto& s : sd->switches) {
        for (std::size_t k = 0; k < s.keys.size() && k < 2; ++k) {
            const auto key = parse_cab_key(s.keys[k]);
            if (!key.key) continue;
            const int direction = s.keys.size() >= 2 ? (k == 0 ? 1 : -1) : 0;
            bindings_.push_back({s.id, key.key, key.shift, key.ctrl, direction});
        }
    }
    // The КЛУБ's buttons on the numeric keypad (key_layout.hpp,
    // klub_numpad): its cab's KLUB_B*ID switches there.
    const auto* definition = driver_ ? driver_->consist().car_definition(car) : nullptr;
    if (definition && definition->engine) {
        const auto klub = trainplugin::klub_parameters(*definition->engine);
        if (klub.present) {
            for (const auto& cab : klub.cabs) {
                for (const auto& [id, press] : cab.keys) {
                    if (id < 0 || !sd->find_switch(static_cast<std::uint32_t>(id))) continue;
                    int key = 0;
                    switch (press.key) {
                    case simulation::KlubKey::digit: key = GLFW_KEY_KP_0 + static_cast<int>(press.digit); break;
                    case simulation::KlubKey::track: key = GLFW_KEY_KP_MULTIPLY; break;
                    case simulation::KlubKey::command: key = GLFW_KEY_KP_DIVIDE; break;
                    case simulation::KlubKey::enter: key = GLFW_KEY_KP_ENTER; break;
                    default: break;
                    }
                    if (key != 0) bindings_.push_back({static_cast<std::uint32_t>(id), key, false, false, 0, true});
                }
            }
        }
    }
}

bool LegacyCab::reconsist(const core::Vfs& vfs, const std::vector<std::vector<LegacyCarRef>>& trains,
                          const std::vector<simulation::Train*>& sims) {
    if (!driver_) return false;
    release_desk();
    const auto before = driver_->consist().player();
    const bool ok = driver_->reconsist(vfs, trains, sims);
    take_log();
    if (!ok) return false;
    // What the mouse holds in the player's cab stays held (at its car's new
    // place); in another car it is let go.
    const auto player = driver_->consist().player();
    if (held_ && held_->car == before) held_->car = player; else held_.reset();
    for (auto& each : letting_go_)
        if (each.car == before) each.car = player;
    std::set<std::uint64_t> off_rest;
    for (const auto k : off_rest_)
        if ((k >> 32) == before) off_rest.insert((static_cast<std::uint64_t>(player) << 32) | (k & 0xFFFFFFFFu));
    off_rest_ = std::move(off_rest);
    if (drag_ && drag_->car == before) drag_->car = player; else drag_.reset();
    std::map<std::uint64_t, std::uint8_t> going_down;
    for (const auto& [k, v] : going_down_)
        if ((k >> 32) == before) going_down[(static_cast<std::uint64_t>(player) << 32) | (k & 0xFFFFFFFFu)] = v;
    going_down_ = std::move(going_down);
    if (player < trains[0].size()) bind_keys(player);
    return true;
}

bool LegacyCab::enter(const std::size_t car, const simulation::Train& train, const int state) {
    if (!driver_ || !driver_->consist().has_dll(car) || car == driver_->consist().player()) return false;
    release_desk();
    release_keys();
    held_.reset();
    drag_.reset();
    const bool ok = driver_->enter(car, train, state);
    take_log();
    if (!ok) return false;
    bind_keys(car);
    return true;
}

void LegacyCab::log(std::string line) {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    if (line.empty()) return;
    // A DLL's ShellExecute (the host opens nothing): for the game to decide.
    static constexpr std::string_view open_mark = "openrts-open: ";
    if (line.starts_with(open_mark)) {
        if (shell_asked_.size() < 16) shell_asked_.push_back(line.substr(open_mark.size()));
        return;
    }
    log_.push_back(std::move(line));
    while (log_.size() > 40) log_.pop_front();
}

const std::array<float, 8>* LegacyCab::sound_variables(std::size_t car) const {
    return driver_ ? driver_->sound_variables(0, car) : nullptr;
}

const std::array<float, 8>* LegacyCab::cab_sound_variables(std::size_t car) const {
    return driver_ ? driver_->cab_sound_variables(car) : nullptr;
}

const std::array<float, 8>* LegacyCab::aux_sound_variables(std::size_t car, std::size_t library) const {
    return aux_sound_variables(0, car, library);
}

const std::array<float, 8>* LegacyCab::sound_variables(std::size_t train, std::size_t car) const {
    return driver_ ? driver_->sound_variables(train, car) : nullptr;
}

const std::array<float, 8>* LegacyCab::aux_sound_variables(std::size_t train, std::size_t car, std::size_t library) const {
    return driver_ ? driver_->aux_sound_variables(train, car, library) : nullptr;
}

void LegacyCab::step(const std::vector<const simulation::Train*>& trains, std::vector<Triggers>& posted) {
    posted.assign(trains.size(), {});
    if (!driver_) return;
    const bool ok = driver_->step(trains, posted);
    take_log();
    // Its DLL busy (a call over 3 s, as an internet radio's stream opening):
    // said once, and once it answers again.
    if (const bool busy = driver_->consist().busy(); busy != busy_logged_) {
        busy_logged_ = busy;
        const auto line = busy ? std::string(tr("the locomotive's DLL is busy (a call longer than 3 s): the train goes on as it was"))
                               : std::string(tr("the locomotive's DLL answers again"));
        log(line);
        std::cout << line << std::endl;
    }
    if (ok) {
        stop_logged_.clear();
    } else if (const auto& error = driver_->consist().error(); error != stop_logged_) {
        stop_logged_ = error;
        log(tr("the DLL host stopped: ") + error);
        std::cout << tr("the DLL host stopped: ") << error << std::endl;
    }
}

const dllhost::CarOutput* LegacyCab::out_of(const std::size_t car) const {
    if (remote_) return remote_->output ? remote_->output(car) : nullptr;
    return driver_ ? driver_->consist().output(car) : nullptr;
}

const formats::CabDescription* LegacyCab::cab_of(const std::size_t car) const {
    if (remote_) return remote_->cab ? remote_->cab(car) : nullptr;
    return driver_ ? driver_->consist().cab(car) : nullptr;
}

bool LegacyCab::apply_operate(const std::size_t car, const std::uint32_t id, const std::uint32_t state) {
    if (remote_) {
        if (remote_->operate) remote_->operate(car, id, state);
        return true;
    }
    return driver_ && driver_->consist().operate(car, id, state);
}

bool LegacyCab::apply_drag(const std::size_t car, const std::uint32_t id, const float delta, const bool release) {
    if (remote_) {
        if (remote_->drag) remote_->drag(car, id, delta, release);
        return true;
    }
    return driver_ && driver_->consist().drag(car, id, delta, release);
}

std::uint32_t LegacyCab::next_serial() noexcept {
    static std::uint32_t last = 0;
    return ++last;
}

bool LegacyCab::desk_set(const std::uint32_t id, const std::uint32_t state) { return operate(id, state, SIZE_MAX, true); }

bool LegacyCab::desk_slide(const std::uint32_t id, const float delta) {
    if (!working()) return false;
    const bool moved = delta == 0.0f || apply_drag(player(), id, delta, false);
    take_log();
    return moved;
}

void LegacyCab::desk_let_go(const std::uint32_t id) {
    if (working()) let_go(player(), id);
}

void LegacyCab::desk_hold(const std::uint32_t id, const bool held, const bool smooth) {
    if (held) {
        if (!desk_held_.emplace(id, smooth).second) return;
    } else if (desk_held_.erase(id) == 0) {
        return;
    }
    if (!smooth || !working()) return;
    if (driver_) driver_->consist().set_smooth_switch(player(), id, held);
    if (!held) (void)apply_drag(player(), id, 0.0f, true);
}

void LegacyCab::release_desk() {
    const auto held = desk_held_;
    for (const auto& [id, smooth] : held) desk_hold(id, false, smooth);
}

bool LegacyCab::in_hand(const std::uint32_t id) const {
    return (drag_ && drag_->id == id && drag_->car == player()) || (held_ && held_->id == id && held_->car == player()) || key_held(id, 0);
}

std::uint32_t LegacyCab::touched(const std::uint32_t id) const {
    const auto at = touched_.find(id);
    return at == touched_.end() ? 0u : at->second;
}

void LegacyCab::take_log() {
    if (!driver_) return;
    // In the log file too: a library switched off after its crash was said in
    // the DLL window alone (until 2026-12-27), so a log sent by a tester could
    // not show it. What a DLL asks to open is the game's to say.
    for (auto& line : driver_->take_log()) {
        if (!line.starts_with("openrts-open: ")) std::cout << line << std::endl;
        log(std::move(line));
    }
}

std::unique_ptr<LegacyCab> LegacyCab::remote(Remote target, const std::size_t player) {
    std::unique_ptr<LegacyCab> cab(new LegacyCab());
    cab->remote_ = std::move(target);
    cab->remote_player_ = player;
    cab->bind_keys(player);
    return cab;
}

void LegacyCab::set_remote_player(const std::size_t car) {
    if (!remote_ || car == remote_player_) return;
    release_desk();
    release_keys();
    held_.reset();
    drag_.reset();
    remote_player_ = car;
    bind_keys(car);
}

bool LegacyCab::operate_switch(const std::size_t car, const std::uint32_t id, const std::uint32_t state) {
    if (!driver_) return false;
    const bool done = driver_->consist().operate(car, id, state);
    take_log();
    return done;
}

void LegacyCab::click_screen(const std::uint32_t display, const std::size_t object, const std::size_t car) {
    if (!working()) return;
    (void)apply_operate(car_or_player(car), dllhost::screen_click_id(display, static_cast<std::uint32_t>(object)), 1);
    take_log();
}

void LegacyCab::drag_switch(const std::size_t car, const std::uint32_t id, const float delta, const bool release) {
    if (!driver_) return;
    driver_->consist().drag(car, id, delta, release);
    take_log();
}

std::size_t LegacyCab::car_or_player(const std::size_t car) const {
    return car == SIZE_MAX ? player() : car;
}

bool LegacyCab::has_cab(const std::size_t car) const {
    if (remote_) return cab_of(car) && out_of(car);
    return driver_ && driver_->consist().cab(car) && driver_->consist().output(car) && driver_->consist().has_dll(car);
}

std::uint32_t LegacyCab::next_state(std::uint32_t id, int direction, bool shift, std::size_t car) {
    car = car_or_player(car);
    const auto* out = out_of(car);
    const auto* sd = cab_of(car);
    const auto* spec = sd ? sd->find_switch(id) : nullptr;
    if (!out || id >= out->switches.size() || !spec) return 0;
    const auto& sw = out->switches[id];
    std::uint32_t s = sw.set_state;
    if (sw.flags & formats::cab_disabled) return s;
    const bool key = (sw.flags & formats::cab_key) != 0;
    const bool loop = (sw.flags & formats::cab_loop) != 0;
    const std::uint32_t n = spec->num_states + (key ? 1u : 0u);
    auto& down = going_down_[static_cast<std::uint64_t>(car) << 32 | id];
    const std::uint32_t low = key ? 1u : 0u;
    if (key) {
        // RTS 0x437AA4: the key goes in at InitialState + 1 and comes out
        // from there with Shift (the ED9M's reverser: at neutral).
        if (s == 0) return spec->initial_state + 1;           // insert the key
        if (s - 1 == spec->initial_state && shift) return 0;  // Shift: take it out
    }
    // A click ping-pongs (`down` remembers the way); a key of a pair goes its own way.
    if (direction < 0 || (direction == 0 && down)) {
        if (s > low) return s - 1;
        if (loop) return n - 1;
        if (direction == 0) {
            down = 0;
            return s + 1 < n ? s + 1 : s;
        }
        return s;
    }
    if (s + 1 < n) return s + 1;
    if (loop) return low;
    if (direction == 0) {
        down = 1;
        return s > low ? s - 1 : s;
    }
    return s;
}

void LegacyCab::click(const std::uint32_t id, const int direction, const bool shift, std::size_t car) {
    if (!working()) return;
    car = car_or_player(car);
    const auto* out = out_of(car);
    if (!out || id >= out->switches.size()) return;
    const auto& sw = out->switches[id];
    // RTS 0x4121BC: a button (NONFIXED, not a lever you drag) goes one step
    // up and stays there while the mouse button is down.
    const bool button = (sw.flags & formats::cab_non_fixed) != 0 &&
                        (sw.flags & (formats::cab_controller_x | formats::cab_controller_y)) == 0 &&
                        (sw.flags & formats::cab_disabled) == 0;
    if (direction == 0 && button) {
        release();
        const auto next = next_state(id, 1, shift, car);
        if (next != sw.set_state) operate(id, next, car);
        held_ = Held{.car = car, .id = id, .at = mouse_clock_};
        return;
    }
    const auto next = next_state(id, direction, shift, car);
    if (next != sw.set_state) operate(id, next, car);
}

bool LegacyCab::grab(const std::uint32_t id, const float frames_per_state, std::size_t car) {
    if (!working()) return false;
    car = car_or_player(car);
    const auto* sd = cab_of(car);
    const auto* spec = sd ? sd->find_switch(id) : nullptr;
    if (!spec || (spec->flags & (formats::cab_controller_x | formats::cab_controller_y)) == 0
        || (spec->flags & formats::cab_disabled) != 0)
        return false;
    release();
    Drag d{.car = car, .id = id, .precision = {spec->precision[0], spec->precision[1]}, .flags = spec->flags};
    // Smoothly with a SwitchPrecision and an animated node (0x437E64): the
    // cursor's move in the node's frames, turned into positions.
    if ((d.precision[0] != 0.0f || d.precision[1] != 0.0f) && frames_per_state > 0.0f) d.frames_per_state = frames_per_state;
    drag_ = d;
    return true;
}

void LegacyCab::drag(const float dx, const float dy, const bool shift) {
    if (!drag_ || !working()) return;
    const auto d = *drag_;
    if (d.frames_per_state > 0.0f) {
        const float delta = (dx * d.precision[0] + dy * d.precision[1]) / d.frames_per_state;
        if (delta != 0.0f) {
            (void)apply_drag(d.car, d.id, delta, false);
            if (d.car == player()) ++touched_[d.id];
        }
        take_log();
        return;
    }
    // One step in the move's direction, then the hold ends (CONTROLLERX
    // first; the cursor's y grows downwards, up is +1).
    float along = 0.0f;
    if ((d.flags & formats::cab_controller_x) != 0) along = dx;
    if (along == 0.0f && (d.flags & formats::cab_controller_y) != 0) along = -dy;
    if (along == 0.0f) return;
    drag_.reset();
    // With Shift a KEY switch's key comes out at its insert position.
    click(d.id, along > 0.0f ? 1 : -1, shift, d.car);
    // A NONFIXED one (the EP1M's windscreen blind joysticks) stays there
    // while the button is down and goes back to its FixedState when it is
    // let go (0x4121BC), as a button does.
    if ((d.flags & formats::cab_non_fixed) != 0) held_ = Held{.car = d.car, .id = d.id, .at = mouse_clock_};
}

void LegacyCab::drag_end() {
    const auto d = std::exchange(drag_, std::nullopt);
    if (!d || !working()) return;
    if (d->frames_per_state > 0.0f) (void)apply_drag(d->car, d->id, 0.0f, true);
    // A NONFIXED switch goes back to its FixedState (0x4121BC).
    if ((d->flags & formats::cab_non_fixed) != 0) {
        if (held_ && held_->car == d->car && held_->id == d->id) held_.reset();
        let_go(d->car, d->id);
    }
    take_log();
}

void LegacyCab::release() {
    const auto held = std::exchange(held_, std::nullopt);
    if (!held || !working()) return;
    // Held its least yet (a quick click, or the press and the let-go in one
    // frame): let go once it has been, so the DLL's step sees it pressed.
    if (mouse_clock_ - held->at < min_hold) {
        letting_go_.push_back(*held);
        return;
    }
    let_go(held->car, held->id);
}

void LegacyCab::return_mouse(const float dt) {
    mouse_clock_ += dt;
    if (letting_go_.empty()) return;
    if (!working()) {
        letting_go_.clear();
        return;
    }
    std::erase_if(letting_go_, [&](const Held& each) {
        if (mouse_clock_ - each.at < min_hold) return false;
        let_go(each.car, each.id);
        return true;
    });
}

void LegacyCab::let_go(const std::size_t car, const std::uint32_t id) {
    const auto* out = out_of(car);
    if (!out || id >= out->switches.size()) return;
    // Back to the rest position (RTS: FixedState, then SetState is forced there).
    const auto rest = out->switches[id].fixed_state;
    if (out->switches[id].set_state != rest || off_rest_.contains((static_cast<std::uint64_t>(car_or_player(car)) << 32) | id))
        operate(id, rest, car);
    // The player's cab: asked again each frame till it shows at rest (the
    // DLL may refuse while another is held), as a key's (return_released).
    if (car_or_player(car) == player()) returning_.insert(id);
}

bool LegacyCab::operate(std::uint32_t id, std::uint32_t state, std::size_t car, const bool by_desk) {
    if (!working()) return false;
    const auto at = car_or_player(car);
    if (!by_desk && at == player()) ++touched_[id];
    const auto* sd = cab_of(at);
    const auto* spec = sd ? sd->find_switch(id) : nullptr;
    const auto* out = out_of(at);
    const bool non_fixed = spec && (spec->flags & formats::cab_non_fixed) != 0 && out && id < out->switches.size();
    const auto rest = non_fixed ? out->switches[id].fixed_state : 0u;
    // A refusal is the DLL's normal answer (an interlock); nothing to log.
    const bool allowed = apply_operate(at, id, state);
    // A NONFIXED switch off its rest by this cab (the DLL let it), or back
    // (off_rest_).
    if (non_fixed) {
        const auto k = (static_cast<std::uint64_t>(at) << 32) | id;
        if (state == rest) off_rest_.erase(k);
        else if (allowed) off_rest_.insert(k);
    }
    take_log();
    return allowed;
}

void LegacyCab::release_keys() {
    keys_down_.clear();
    if (!working()) return;
    const auto car = player();
    const auto* out = out_of(car);
    const auto* sd = cab_of(car);
    if (!out || !sd) return;
    for (const auto& b : bindings_) {
        const auto* spec = sd->find_switch(b.id);
        if (!spec || (spec->flags & formats::cab_non_fixed) == 0 || b.id >= out->switches.size()) continue;
        const auto& sw = out->switches[b.id];
        if (sw.set_state != sw.fixed_state) operate(b.id, sw.fixed_state);
    }
    take_log();
}

void LegacyCab::return_released(const float dt) {
    clock_ += dt;
    // At the start no key is held: RTS's key poll (0x414340, every frame)
    // takes a NONFIXED switch with a key that its DLL's Init left off its
    // FixedState back there (testers 2026-12-04: the ВЛ80с's hot start left
    // its МВ 4 and phase splitter buttons on, as the ВЛ80Т's switches).
    if (!start_returned_ && working() && clock_ >= 1.0) {
        start_returned_ = true;
        const auto* out = out_of(player());
        const auto* sd = cab_of(player());
        for (const auto& b : bindings_) {
            const auto* spec = sd ? sd->find_switch(b.id) : nullptr;
            if (!spec || !out || (spec->flags & formats::cab_non_fixed) == 0 || b.id >= out->switches.size()) continue;
            if (out->switches[b.id].set_state != out->switches[b.id].fixed_state) returning_.insert(b.id);
        }
    }
    if (returning_.empty()) return;
    if (!working()) {
        returning_.clear();
        return;
    }
    const auto* out = out_of(player());
    if (!out) return;
    for (auto it = returning_.begin(); it != returning_.end();) {
        const auto id = *it;
        // Held again, by a key or the mouse: it stays.
        const bool mouse = held_ && held_->id == id && car_or_player(held_->car) == player();
        if (id >= out->switches.size() || key_held(id, 0) || mouse || desk_holds(id)) {
            it = returning_.erase(it);
            continue;
        }
        // Held its least yet (a quick tap): back once it has been.
        if (const auto at = pressed_at_.find(id); at != pressed_at_.end() && clock_ - at->second < min_hold) {
            ++it;
            continue;
        }
        const auto& sw = out->switches[id];
        if (sw.set_state == sw.fixed_state && !off_rest_.contains((static_cast<std::uint64_t>(player()) << 32) | id)) {
            it = returning_.erase(it);
            continue;
        }
        operate(id, sw.fixed_state);
        ++it;
    }
}

bool key_reaches(const formats::CabSwitch& control, const std::optional<glm::vec3>& eye) {
    if (!eye || (control.flags & formats::cab_check_distance) == 0 || control.radius <= 0.0f) return true;
    const glm::vec3 at{control.position[0], control.position[1], control.position[2]};
    return glm::distance(*eye, at) <= control.radius;
}

bool LegacyCab::key_held(const std::uint32_t id, const int direction) const {
    for (const auto& b : bindings_)
        if (b.id == id && (direction == 0 || b.direction == direction) && keys_down_.contains(b.key)) return true;
    return false;
}

void LegacyCab::key(const KeyEvent& event, const std::optional<glm::vec3>& eye) {
    if (event.down) keys_down_.insert(event.key);
    else keys_down_.erase(event.key);
    // The release's switches (pressed_by_key_), taken now: read in the loop below.
    std::set<std::uint32_t> released;
    if (!event.down) {
        if (const auto held = pressed_by_key_.find(event.key); held != pressed_by_key_.end()) {
            released = std::move(held->second);
            pressed_by_key_.erase(held);
        }
    }
    if (!working() || !keyboard()) return;
    const auto* out = out_of(player());
    for (const auto& b : bindings_) {
        // The keypad's КЛУБ keys only while it is the КЛУБ's (NumLock on).
        if (b.numpad && event.down && !klub_numpad_active()) continue;
        if (b.key != event.key || b.shift != event.shift || b.ctrl != event.ctrl) {
            // A release counts whatever the modifiers are now.
            if (event.down || b.key != event.key) continue;
        }
        const auto* sd = cab_of(player());
        const auto* spec = sd ? sd->find_switch(b.id) : nullptr;
        if (!spec || !out || b.id >= out->switches.size()) continue;
        const bool non_fixed = (spec->flags & formats::cab_non_fixed) != 0;
        const auto& sw = out->switches[b.id];
        // A press works only the switches within reach (a release lets go
        // of what a press took, wherever he is).
        if (event.down && !key_reaches(*spec, eye)) continue;
        // A PRECISE switch (the ВЛ82м's controller, a handbrake's wheel)
        // steps by its keys as any other, a position a press and one per key
        // delay held (RTS 0x437AA4 / 0x414340; PRECISE and SwitchPrecision
        // are the mouse's, RTSFileReference). From 2026-11-26 its keys
        // dragged it as the mouse, 1.5 positions a second: the ВЛ82м's
        // controller took some eight presses a position, stood between two
        // and clicked every frame (testers 2026-12-04).
        if (!event.down) {
            // RTS 0x414340: a NONFIXED switch returns to its FixedState when
            // its key is let go (RTS steps there one position per key delay);
            // only one this key's press moved.
            const bool moved_by_it = released.contains(b.id);
            const bool off = sw.set_state != sw.fixed_state || off_rest_.contains((static_cast<std::uint64_t>(player()) << 32) | b.id);
            if (non_fixed && moved_by_it && off) {
                const auto at = pressed_at_.find(b.id);
                if (at == pressed_at_.end() || clock_ - at->second >= min_hold) operate(b.id, sw.fixed_state);
                returning_.insert(b.id); // a quick tap: return_released lets it go once held min_hold
            }
            continue;
        }
        if (non_fixed) {
            pressed_by_key_[event.key].insert(b.id);
            pressed_at_[b.id] = clock_;
        }
        if (non_fixed && b.direction == 0) {
            // Held: one step up from a pressed position, else RTS's click step.
            const auto next = next_state(b.id, sw.set_state != 0 ? 1 : 0, event.shift);
            if (next != sw.set_state) operate(b.id, next);
            continue;
        }
        const auto next = next_state(b.id, b.direction, event.shift);
        if (next != out->switches[b.id].set_state) operate(b.id, next);
    }
}

void LegacyCab::draw_window(const std::function<void()>& extra) {
#ifdef OPENRTS_HAS_IMGUI
    if (!driver_) return;
    const auto player = driver_->consist().player();
    ImGui::SetNextWindowSize(ImVec2(560.0f, 620.0f), ImGuiCond_FirstUseEver);
    ui::keep_in_game_view("###legacy_cab"); // in the map editor: inside the game's picture
    // Its text wraps at its shown edge; what cannot scrolls sideways.
    if (!ImGui::Begin(tr("Cab (locomotive DLL)###legacy_cab"), nullptr, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::End();
        return;
    }
    ImGui::PushTextWrapPos(ui::wrap_pos_here());
    const auto* out = driver_->consist().output(player);
    if (!driver_->consist().alive()) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "%s %s", tr("The DLL host stopped:"), driver_->consist().error().c_str());
    }
    for (const auto& m : driver_->consist().modules()) {
        const auto path = trainplugin::utf16_to_utf8(m.path);
        const auto slash = path.find_last_of("/\\");
        ImGui::TextDisabled("%s: %s, TS_VERSION %u", path.substr(slash == std::string::npos ? 0 : slash + 1).c_str(),
                            m.status == 0 ? tr("loaded") : m.status > 0 ? tr("not loaded") : tr("refused"), m.version[1]);
    }
    // On foot they are on whatever is chosen (the box shows it, greyed).
    bool keys_on = keyboard();
    ImGui::BeginDisabled(on_foot_);
    if (ImGui::Checkbox(tr("Cab keys (as in RTS; the camera keys are off; on foot always on)"), &keys_on)) keyboard_ = keys_on;
    ImGui::EndDisabled();
    if (extra) extra();
    if (out) {
        const auto& e = out->engine;
        ImGui::Text(tr("Force %.1f kN  notch %u  reverser %d  pantographs %u  main switch %u"), e.force / 1000.0f,
                    e.throttle, e.reverse, e.panto, e.main_switch);
        ImGui::Text(tr("Equalising reservoir %.2f atm  brake pipe rate %.3f  independent %.2f"), e.equalising,
                    e.train_pipe_rate, e.independent_brake);
    }
    const auto* sd = driver_->consist().cab(player);
    if (sd && out && ImGui::CollapsingHeader(tr("Switches"), ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::InputText(tr("Filter"), filter_, sizeof(filter_));
        const auto filter = lower(filter_);
        if (ImGui::BeginTable("##switches", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                              ImVec2(0.0f, 260.0f))) {
            ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 34.0f);
            ImGui::TableSetupColumn(tr("Switch"));
            ImGui::TableSetupColumn(tr("State"), ImGuiTableColumnFlags_WidthFixed, 150.0f);
            ImGui::TableSetupColumn(tr("Keys"), ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableHeadersRow();
            for (const auto& s : sd->switches) {
                if (s.id >= out->switches.size()) continue;
                const auto label = s.name + " " + s.hint;
                if (!filter.empty() && lower(label).find(filter) == std::string::npos) continue;
                const auto& st = out->switches[s.id];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%u", s.id);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(label.c_str());
                const bool key = (s.flags & formats::cab_key) != 0;
                const std::uint32_t position = key ? (st.state ? st.state - 1 : 0) : st.state;
                if (position < s.state_hints.size() && !(key && st.state == 0)) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", s.state_hints[position].c_str());
                }
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(s.id));
                if (ImGui::SmallButton("-")) operate(s.id, next_state(s.id, -1, false));
                ImGui::SameLine();
                if (key && st.state == 0)
                    ImGui::Text(tr("key out"));
                else
                    ImGui::Text("%u/%u%s", st.state, s.num_states + (key ? 1u : 0u), st.state != st.set_state ? " ..." : "");
                ImGui::SameLine();
                if (ImGui::SmallButton("+")) operate(s.id, next_state(s.id, 1, false));
                ImGui::PopID();
                ImGui::TableNextColumn();
                std::string keys;
                for (const auto& k : s.keys) keys += (keys.empty() ? "" : " ") + k;
                ImGui::TextUnformatted(keys.c_str());
            }
            ImGui::EndTable();
        }
    }
    if (sd && out && ImGui::CollapsingHeader(tr("Displays"))) {
        if (ImGui::BeginTable("##displays", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 200.0f))) {
            ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 34.0f);
            ImGui::TableSetupColumn(tr("Display"));
            ImGui::TableSetupColumn(tr("Value"), ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableHeadersRow();
            for (const auto& d : sd->displays) {
                if (d.id >= out->displays.size()) continue;
                const auto& v = out->displays[d.id];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%u", d.id);
                ImGui::TableNextColumn();
                ImGui::Text("%s %s", d.name.c_str(), d.hint.c_str());
                ImGui::TableNextColumn();
                if (d.type == formats::CabDisplayType::lamp)
                    ImGui::Text(v.state ? tr("on (%u)") : tr("off"), v.state);
                else
                    ImGui::Text("%.2f (%u)", v.value, v.state);
            }
            ImGui::EndTable();
        }
    }
    if (ImGui::CollapsingHeader(tr("DLL messages"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const auto& line : log_) ImGui::TextWrapped("%s", line.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::End();
#endif
}

} // namespace openrts::viewer
