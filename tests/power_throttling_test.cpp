// Windows' power throttling off for an openRTS program (platform/src/
// power_throttling.cpp): asked, then read back from Windows; its line in
// Russian and in English.
#include <iostream>
#include <string>

#include <openrts/platform/power_throttling.hpp>
#include <openrts/ui/text.hpp>

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

} // namespace

int main() {
    using namespace openrts::platform;
#ifdef _WIN32
    const auto result = never_throttle();
    check(result.state == PowerThrottling::never || result.state == PowerThrottling::speed_only || result.state == PowerThrottling::unsupported,
          "asked (" + std::to_string(static_cast<int>(result.state)) + ", error " + std::to_string(result.error) + ")");
    PowerThrottlingState state;
    if (result.state != PowerThrottling::unsupported && read_power_throttling(state)) {
        // The speed under the process's control and not throttled; the
        // timers' rule too where Windows took it.
        check((state.controlled & 0x1) != 0 && (state.throttled & 0x1) == 0, "the speed: controlled, never throttled");
        if (result.state == PowerThrottling::never)
            check((state.controlled & 0x4) != 0 && (state.throttled & 0x4) == 0, "the timers' resolution: controlled, never throttled");
        std::cout << "power throttling: controlled " << state.controlled << ", throttled " << state.throttled << '\n';
    } else {
        std::cout << "power throttling: Windows does not say (" << static_cast<int>(result.state) << ")\n";
    }
    // Asked again: the same (each program asks once, a second ask harms nothing).
    check(never_throttle().state == result.state, "asked twice");
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    const auto russian = never_throttle_line();
    check(russian.find("Энергосбережение Windows") != std::string::npos, "the line in Russian: " + russian);
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    const auto english = never_throttle_line();
    check(english.find("Windows power saving") != std::string::npos, "the line in English: " + english);
    std::cout << russian << '\n';
#else
    check(never_throttle().state == PowerThrottling::unsupported && never_throttle_line().empty(), "nothing off Windows");
#endif
    if (failures == 0) std::cout << "power throttling: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
