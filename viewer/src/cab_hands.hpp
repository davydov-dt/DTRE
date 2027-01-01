// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The controls of the cab the player drives from, one list whatever runs it
// (RTS's DLLs, here or at the engineer a helper sits by; a plugin; the keys
// alone), for the hands that are not the mouse or the keyboard: the player's
// own control desk (desk_controls.hpp). What such a hand does goes the way a
// click goes: a position at a time, the DLL asked before each.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace openrts::formats {
struct CabDescription;
struct CabSwitch;
} // namespace openrts::formats
namespace openrts::simulation {
struct DriverHandles;
}
namespace openrts::trainplugin {
class NativeLocomotive;
}

namespace openrts::viewer {

class LegacyCab;

// What a control is, where its cab says it: by its keys, which every RTS
// cab gives the same handles (AssignKey: A / D the controller, W / S the
// reverser, ' / ; the train brake, [ / ] the independent one ...).
enum class CabRole : std::uint8_t {
    none,
    throttle,
    reverser,
    train_brake,
    independent_brake,
    vigilance,      // РБ
    horn,           // the typhon
    whistle,
    sander,
    epk,
    engine_release, // the locomotive's brakes let off
};
inline constexpr std::size_t cab_role_count = 11;
// As kept in files: "throttle", "train_brake" ...; "" none.
[[nodiscard]] std::string_view cab_role_key(CabRole role) noexcept;
[[nodiscard]] CabRole cab_role(std::string_view key) noexcept;
// As shown to the player.
[[nodiscard]] const char* cab_role_name(CabRole role);

struct CabPosition {
    // What the position is, the same in every cab that has it: "II", "Va",
    // "forward", "0", "5"; else the cab's word for it.
    std::string key;
    std::string label;   // as the cab names it
    std::uint32_t state = 0; // the switch's State there
    bool named = true; // false: the cab names others and not this one (a handle passes it)
};

struct CabControl {
    std::uint32_t id = 0;
    std::string name;  // the .sd's, one of its kind in the cab
    std::string label; // what it is, to the player
    CabRole role = CabRole::none;
    // One way in every cab, whatever way its States go: the controller to
    // more traction, the reverser forward, the brakes to more braking.
    std::vector<CabPosition> positions;
    int rest = -1;       // a button's: where it springs back to; -1: it stays
    int neutral = 0;     // where it starts (a KEY switch: where its key goes in and out)
    bool key = false;    // it has a key: key_out besides its positions
    bool smooth = false; // it can stand between two positions

    [[nodiscard]] int position_of(std::string_view key) const noexcept; // -2 none
};
// A KEY switch with its key out (the reverser's handle taken away).
inline constexpr int key_out = -1;
inline constexpr std::string_view key_out_name = "key out";

struct CabControlState {
    int at = 0;    // the position it is in
    int asked = 0; // the one it goes to
    float exact = 0.0f; // where it is, between two when smooth
    bool known = false;
    bool disabled = false; // the cab has it off
    bool in_hand = false;  // the mouse or a key has it now
    std::uint32_t touched = 0; // another number each time the mouse or a key moved it
};

// `exact` positions from 0 as a State of the cab's switch, between two as
// well (its node's frames go by it).
[[nodiscard]] float state_between(const CabControl& control, float exact);

// A handle may be drawn by the real one and not by the cab (a desk's
// `follow_axis`, a program's "draw"), but only while the cab goes along: it
// is where it was sent, or on its way there. A cab that takes the command
// and does not move (another computer's, whose DLL refused) is on no way:
// after this long the picture is the cab's own again, s.
inline constexpr double picture_patience = 0.5;
class CabWay {
public:
    // Each frame it is on its way; false: it has not moved for too long.
    [[nodiscard]] bool goes(const CabControlState& now, const double clock) noexcept {
        if (since_ < 0.0 || now.asked != asked_ || now.exact != exact_) {
            since_ = clock;
            asked_ = now.asked;
            exact_ = now.exact;
        }
        return clock - since_ <= picture_patience;
    }

private:
    double since_ = -1.0; // when it moved last; < 0: not on its way
    int asked_ = 0;
    float exact_ = 0.0f;
};

// The controls of a cab file. `independent`: the independent brake valve
// can stand between its steps (openRTS's brakes work).
[[nodiscard]] std::vector<CabControl> cab_controls(const formats::CabDescription& cab, bool independent_smooth);

class CabHands {
public:
    virtual ~CabHands() = default;
    CabHands();
    // Another number for each cab taken.
    [[nodiscard]] std::uint32_t serial() const noexcept { return serial_; }
    // Which cab it is, the same for every locomotive with it ("" none: the
    // keys alone).
    [[nodiscard]] const std::string& cab() const noexcept { return cab_; }
    [[nodiscard]] const std::vector<CabControl>& controls() const noexcept { return controls_; }
    // The control with a role; of a cab with two desks in one shape (the
    // VL60's) the one within the engineer's reach, as the keys have it
    // (LegacyCab's key_reaches). -1 none.
    [[nodiscard]] int with_role(CabRole role) const noexcept { return roles_[static_cast<std::size_t>(role)]; }
    // The engineer's eye in the cab's coordinates, wherever the camera is
    // (none, without a 3-D cab: the roles stay where they are).
    void set_eye(const std::optional<glm::vec3>& eye);
    [[nodiscard]] int named(std::string_view name) const noexcept;

    [[nodiscard]] virtual CabControlState state(std::size_t control) const = 0;
    // To `position`, the next one from where it is asked to be (or
    // key_out); false: the cab does not let it.
    virtual bool step(std::size_t control, int position) = 0;
    // A smooth one to `exact` (positions from 0).
    virtual bool slide(std::size_t control, float exact) = 0;
    // A button back to its rest.
    virtual void let_go(std::size_t control) = 0;
    // This hand has it (its springs wait) or has left it.
    virtual void hold(std::size_t control, bool held) = 0;

protected:
    // The controls and which of them has each role.
    void take(std::vector<CabControl> controls, const formats::CabDescription* cab);
    std::vector<CabControl> controls_;
    std::string cab_;

private:
    // The controls with a role and how far they are worked from.
    struct Reach {
        std::size_t control = 0;
        glm::vec3 at{0.0f};
        float radius = 0.0f; // 0: from anywhere
    };
    std::uint32_t serial_;
    std::vector<Reach> reaches_;
    int roles_[cab_role_count];
};

// Why the cab may not let `control` go, to the player: the controller not at
// 0, the reverser at 0, else that it does not.
[[nodiscard]] std::string cab_obstacle(const CabHands& hands, const CabControl& control);

// RTS's DLLs (or the engineer's, a helper's hands).
class LegacyHands final : public CabHands {
public:
    LegacyHands(LegacyCab& legacy, const formats::CabDescription& cab, std::string cab_file);
    [[nodiscard]] CabControlState state(std::size_t control) const override;
    bool step(std::size_t control, int position) override;
    bool slide(std::size_t control, float exact) override;
    void let_go(std::size_t control) override;
    void hold(std::size_t control, bool held) override;

private:
    LegacyCab& legacy_;
};

// A plugin of openRTS's own (native_plugin.hpp).
class NativeHands final : public CabHands {
public:
    // `touched`: by the switch's id, moved by the mouse and the keys.
    NativeHands(trainplugin::NativeLocomotive& engine, const formats::CabDescription& cab, std::string cab_file,
                const std::vector<std::uint32_t>& touched);
    [[nodiscard]] CabControlState state(std::size_t control) const override;
    bool step(std::size_t control, int position) override;
    bool slide(std::size_t control, float exact) override;
    void let_go(std::size_t control) override;
    void hold(std::size_t, bool) override {}

private:
    trainplugin::NativeLocomotive& engine_;
    const std::vector<std::uint32_t>& touched_;
};

// A locomotive without a DLL: the handles the keys work.
class KeyboardHands final : public CabHands {
public:
    // `forward`: the cab's forward in the reverser's terms (+1 / -1).
    KeyboardHands(simulation::DriverHandles& handles, std::function<int()> forward);
    [[nodiscard]] CabControlState state(std::size_t control) const override;
    bool step(std::size_t control, int position) override;
    bool slide(std::size_t control, float exact) override;
    void let_go(std::size_t control) override;
    void hold(std::size_t control, bool held) override;
    // The brake's handle is held (in I: it does not spring back).
    [[nodiscard]] bool holds_brake() const noexcept { return held_brake_; }
    // What the hand holds now, or asked once since the last call, of what
    // SceneInput has as keys.
    struct Systems {
        bool horn = false, sander = false;                                        // held
        bool bell = false, pantographs = false, doors_left = false, doors_right = false, ep = false; // once
    };
    [[nodiscard]] Systems take_systems() noexcept;

private:
    simulation::DriverHandles& handles_;
    std::function<int()> forward_;
    std::vector<int> pressed_; // by control: 1 the hand holds it, or a switch's state
    Systems once_;
    bool held_brake_ = false;
};

} // namespace openrts::viewer
