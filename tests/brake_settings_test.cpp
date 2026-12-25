// The train physics settings the start menu, the game's menu and the Train
// window share (viewer/src/brake_settings_ui): derailment (2026-12-20) is on
// by default and in both presets, not part of them (a preset chosen keeps
// the player's choice, and turning it off leaves the preset as it was), and
// is remembered and read back. Its own settings folder.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "../viewer/src/brake_settings_ui.hpp"
#include "../viewer/src/viewer_state.hpp"

namespace {

namespace fs = std::filesystem;
using namespace openrts::viewer;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

[[nodiscard]] std::string state_text() {
    std::ifstream in(user_data_directory() / "viewer_state.ini", std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

int main() {
    // A settings folder of its own (viewer_state: %LOCALAPPDATA%\openRTS).
    const auto folder = fs::temp_directory_path() / "openrts_brake_settings_test";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder / "openRTS");
    // An empty one there: no older settings copied in from beside the program.
    std::ofstream(folder / "openRTS" / "viewer_state.ini").close();
#ifdef _WIN32
    _putenv_s("LOCALAPPDATA", folder.string().c_str());
#else
    setenv("XDG_DATA_HOME", folder.string().c_str(), 1);
#endif

    // Nothing kept: derailment on, the openRTS preset.
    const auto fresh = load_brake_settings();
    check(fresh.derailment, "nothing kept: derailment on");
    check(brake_preset_of(fresh) == BrakePreset::openrts, "nothing kept: the openRTS preset");

    // Both presets derail (RTS does).
    check(brake_preset(BrakePreset::openrts, BrakeSettings{}).derailment, "the openRTS preset: derailment on");
    check(brake_preset(BrakePreset::rts, BrakeSettings{}).derailment, "the RTS preset: derailment on");

    // Turned off: the preset stays what it was, and a preset chosen keeps it.
    auto off = fresh;
    off.derailment = false;
    check(brake_preset_of(off) == BrakePreset::openrts, "derailment off: still the openRTS preset");
    const auto rts = brake_preset(BrakePreset::rts, off);
    check(!rts.derailment && brake_preset_of(rts) == BrakePreset::rts, "the RTS preset chosen: derailment stays off");
    check(!brake_preset(BrakePreset::openrts, rts).derailment, "back to the openRTS preset: derailment stays off");

    // Remembered and read back.
    remember_brake_settings(off);
    check(remembered("derailment").value_or("") == "0", "derailment off remembered as derailment=0");
    check(state_text().find("derailment=0") != std::string::npos, "derailment=0 written to the settings file");
    check(!load_brake_settings().derailment, "derailment off read back");
    auto on = load_brake_settings();
    on.derailment = true;
    remember_brake_settings(on);
    check(remembered("derailment").value_or("") == "1", "derailment on remembered as derailment=1");
    check(load_brake_settings().derailment, "derailment on read back");
    check(load_brake_settings() == on, "the whole set read back as remembered");

    // The player's own set ("brakes_custom") leaves derailment alone.
    auto own = on;
    own.pressing = 120;
    own.derailment = false;
    remember_brake_settings(own);
    check(brake_preset_of(own) == BrakePreset::own, "a pressing of 120 %: the player's own set");
    auto now = own;
    now.derailment = true;
    check(brake_preset(BrakePreset::own, now).derailment, "the own set chosen: derailment as it is now");

    // The settings' first-time change back to the openRTS preset
    // (brake_defaults below 1: a settings file from before v0.50.0) keeps
    // derailment as it was chosen.
    remember("brake_defaults", "0");
    remember("derailment", "0");
    check(!load_brake_settings().derailment, "the first-time change to the openRTS preset keeps derailment off");
    check(remembered("derailment").value_or("") == "0", "and leaves derailment=0 remembered");

    fs::remove_all(folder, error);
    if (failures == 0) std::cout << "brake settings: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
