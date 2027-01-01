// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The player's own control desks (2026-12-25, a request): any game
// controller Windows sees over HID (a joystick, a wheel, a home-made board
// with potentiometers, encoders and switches), several at once. Here they
// are read; what their axes and buttons work is desk_controls.hpp's.
//
// Not GLFW's joysticks, though the gamepad (gamepad.hpp) stays with them:
// on Windows GLFW reads DirectInput's DIJOYSTATE, 8 axes and 32 buttons (a
// button for each position of a controller, a brake valve and an
// independent brake valve is more already), cannot tell two boards of one
// make apart, and gives zeros before a device has said anything (a brake
// valve would jump). HID itself is read instead (hid.dll, cfgmgr32), on a
// thread of its own that sleeps till a report or a device comes; it is
// started only once there is a desk to work or its window is open.
// Elsewhere than on Windows GLFW's joysticks do.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::viewer {

struct DeskAxis {
    std::string name;           // "X", "Rz", "Slider", "Slider2": HID's usages, the like ones numbered
    std::optional<float> value; // 0..1 of its travel; none till the device has said it
};

struct DeskButton {
    std::string name; // "1", "2" ... as Windows numbers them; "Hat up", "Hat2 left"
    std::optional<bool> down;
    std::uint32_t presses = 0; // since the device came: a press shorter than a frame (an encoder's) counts too
};

struct DeskDevice {
    std::string id;   // "2341:8037", the second of the same make "2341:8037#2" (kept: DeskRegistry)
    std::string name; // the maker's name for it
    std::uint32_t session = 0; // another number each time it comes: its handles' places are news then
    std::vector<DeskAxis> axes;
    std::vector<DeskButton> buttons;

    [[nodiscard]] const DeskAxis* axis(std::string_view wanted) const noexcept;
    [[nodiscard]] const DeskButton* button(std::string_view wanted) const noexcept;
};

// Where the desks' states come from: Windows, a test, a script.
class DeskSource {
public:
    virtual ~DeskSource() = default;
    // The devices there are now into `out`; false: nothing changed since the
    // last call (`out` left as it was).
    virtual bool read(std::vector<DeskDevice>& out) = 0;
};

// Which of several boards of one make is which: by its serial number, else
// by the socket it is in (its path), else the first number not here now (a
// board moved to another socket). Remembered with the assignments, so one
// board unplugged does not make the second the first.
class DeskRegistry {
public:
    struct Known {
        std::string id;     // "2341:8037#2"
        std::string serial; // "" none, or one all its make share
        std::string path;
        std::string name;
    };
    void set_known(std::vector<Known> known) { known_ = std::move(known); }
    [[nodiscard]] const std::vector<Known>& known() const noexcept { return known_; }
    // The id for a device that came; `here`: the ids in use now.
    [[nodiscard]] std::string take(std::uint16_t vendor, std::uint16_t product, const std::string& serial, const std::string& path,
                                   const std::string& name, const std::vector<std::string>& here);

private:
    std::vector<Known> known_;
};

// The game controllers of this computer. `known`: the registry's devices
// from the last run.
[[nodiscard]] std::unique_ptr<DeskSource> system_desks(std::vector<DeskRegistry::Known> known);
// The registry's devices as they are now (to remember); empty for another source.
[[nodiscard]] std::vector<DeskRegistry::Known> known_desks(const DeskSource& source);

// A desk that is a script (OPENRTS_TEST_DESK=<file>, automated runs and the
// tests): JSON5,
//   { devices: [ { id: "f0f0:0001", name: "Test desk", axes: ["X", "Y"], buttons: 20 } ],
//     events: [ { at: 4, axis: "X", to: 0.5, over: 1 }, { at: 6, button: "5", down: true },
//               { at: 9, here: false }, { at: 12, device: 1, here: true } ] }
// `at`: seconds from the first read; `device`: which (0 when not said); an
// axis with no `to` yet is not known; `over`: it goes there in so many
// seconds; `here`: unplugged and plugged in again.
class ScriptedDesks final : public DeskSource {
public:
    // `error`: why it cannot be read (nullptr then).
    [[nodiscard]] static std::unique_ptr<ScriptedDesks> load(const std::filesystem::path& file, std::string& error);
    [[nodiscard]] static std::unique_ptr<ScriptedDesks> parse(std::string_view text, std::string& error);
    // The time the script goes by (the game's; s). Before the first read: 0.
    void set_time(double seconds) noexcept { now_ = seconds; }
    bool read(std::vector<DeskDevice>& out) override;

private:
    struct Event {
        double at = 0.0, over = 0.0;
        std::size_t device = 0;
        std::string axis, button;
        std::optional<float> to;
        std::optional<bool> down, here;
        bool done = false;
        std::optional<float> from; // an axis on its way
    };
    struct Device {
        DeskDevice shown;
        bool here = true;
    };
    std::vector<Device> devices_;
    std::vector<Event> events_;
    std::uint32_t sessions_ = 0;
    double now_ = 0.0;
    bool read_ = false;
};

} // namespace openrts::viewer
