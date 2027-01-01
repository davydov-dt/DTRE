// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The interlocking's АРМ in the game's console mode (arm_console.hpp).

#include "arm_console.hpp"

#ifdef OPENRTS_HAS_IMGUI

#include "net_session.hpp"

#include <openrts/core/user_data.hpp>
#include <openrts/dispatch/workplace.hpp>
#include <openrts/signalling/sim/remote.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <optional>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openrts::viewer {

namespace sim = signalling::sim;
using ui::tr;
using ui::trf;

namespace {

bool console_mode = false;
std::optional<dispatch::Fonts> console_fonts;

// The game's session, as the scene gives it each frame (it may go with the
// scene before the workplace does).
using Slot = std::shared_ptr<NetSession*>;

// A test run's variable, UTF-8 (a station's name in it).
std::string test_variable(const char* name) {
#ifdef _WIN32
    const std::wstring wide_name(name, name + std::strlen(name));
    const DWORD length = GetEnvironmentVariableW(wide_name.c_str(), nullptr, 0);
    if (length == 0) return {};
    std::wstring wide(length, L'\0');
    wide.resize(GetEnvironmentVariableW(wide_name.c_str(), wide.data(), length));
    std::string text(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), static_cast<int>(text.size()), nullptr, nullptr);
    return text;
#else
    const char* text = std::getenv(name);
    return text ? text : "";
#endif
}

// The interlocking's messages by the game's own connection.
class GameWire final : public sim::Wire {
public:
    explicit GameWire(Slot slot) : slot_(std::move(slot)) {}

    [[nodiscard]] bool up() const override { return *slot_ && !(*slot_)->down(); }

    void send(const signalling::wire::Type type, std::string text) override {
        if (*slot_) (void)(*slot_)->send_signalling(static_cast<std::uint32_t>(type), text);
    }

    [[nodiscard]] bool receive(std::uint32_t& type, std::string& text) override {
        if (queue_.empty() && *slot_)
            for (auto& message : (*slot_)->take_signalling()) queue_.push_back(std::move(message));
        if (queue_.empty()) return false;
        type = queue_.front().first;
        text = std::move(queue_.front().second);
        queue_.pop_front();
        return true;
    }

private:
    Slot slot_;
    std::deque<std::pair<std::uint32_t, std::string>> queue_;
};

// The game's connection as the workplace's: up while the game is on the
// server as a console in openRTS's own protocol.
class GameConnection final : public dispatch::ServerConnection {
public:
    GameConnection(Slot slot, std::string address) : slot_(std::move(slot)), address_(std::move(address)) {}

    [[nodiscard]] State state() const override {
        const NetSession* net = *slot_;
        if (!net || net->down()) return State::lost;
        return net->console() && net->protocol() == 2 ? State::up : State::failed;
    }
    [[nodiscard]] std::string error() const override {
        const NetSession* net = *slot_;
        if (!net || net->down()) return tr("the game has lost its server");
        if (net->protocol() != 2) return tr("this server does not speak openRTS's own protocol: it keeps no line for the consoles");
        return tr("the game is not connected as a dispatcher's console");
    }
    [[nodiscard]] std::string address() const override { return address_; }
    [[nodiscard]] std::unique_ptr<sim::Wire> wire() override { return std::make_unique<GameWire>(slot_); }
    [[nodiscard]] double round_trip_ms() const override { return *slot_ ? (*slot_)->round_trip_ms() : -1.0; }

private:
    Slot slot_;
    std::string address_;
};

} // namespace

struct ArmConsole::Impl {
    Slot slot = std::make_shared<NetSession*>(nullptr);
    std::unique_ptr<dispatch::Workplace> workplace;
    bool shown = false;
    bool started = false;
    std::string error;
    // A test run's: the window hidden from this second to that one (of ImGui's time), then shown again.
    double hide_from = -1.0;
    double hide_to = -1.0;

    void open(const std::string& server, const std::string& seat, const std::string& script) {
        dispatch::WorkplaceOptions options;
        options.embedded = true;
        options.seat = seat;
        options.script = script;
        options.records = core::find_user_data_directory() / "arm-records";
        options.connector = [slot = slot, server](const dispatch::ServerAsk&) -> std::unique_ptr<dispatch::ServerConnection> {
            return std::make_unique<GameConnection>(slot, server);
        };
        if (!console_fonts) {
            // The window was made without them (not a console's at its start): the interface's own.
            dispatch::Fonts fonts;
            fonts.ui = fonts.bold = fonts.title = fonts.heading = ImGui::GetFont();
            console_fonts = fonts;
        }
        workplace = dispatch::Workplace::open(options, *console_fonts, error);
    }
};

ArmConsole::ArmConsole() : impl_(std::make_unique<Impl>()) {}
ArmConsole::~ArmConsole() {
    // The workplace's wire looks at the slot: nothing of the game's is behind it any more.
    *impl_->slot = nullptr;
}

void ArmConsole::set_mode(const bool on) { console_mode = on; }
bool ArmConsole::mode() { return console_mode; }

void ArmConsole::load_fonts() { console_fonts = dispatch::load_fonts(); }

bool ArmConsole::takes_escape() const { return impl_->shown && impl_->workplace && impl_->workplace->takes_escape(); }

void ArmConsole::draw(NetSession& net, const std::string& server) {
    auto& s = *impl_;
    *s.slot = &net;
    if (!std::exchange(s.started, true)) {
        // A test run: the window open from the start, at a seat ("dnc", a station's
        // name; "-": none asked), with a script of the workplace's own steps.
        if (const auto seat = test_variable("OPENRTS_TEST_ARM_CONSOLE"); !seat.empty()) {
            s.open(server, seat == "-" ? std::string() : seat, test_variable("OPENRTS_TEST_ARM_SCRIPT"));
            s.shown = s.workplace != nullptr;
            // "12:16": hidden from the 12th second to the 16th (the docked windows must stand as they did).
            if (const auto hide = test_variable("OPENRTS_TEST_ARM_HIDE"); !hide.empty()) {
                char* end = nullptr;
                s.hide_from = std::strtod(hide.c_str(), &end);
                s.hide_to = end && *end == ':' ? std::strtod(end + 1, nullptr) : s.hide_from;
            }
        }
    }
    if (s.workplace && s.hide_to > s.hide_from) {
        const double now = ImGui::GetTime();
        if (now >= s.hide_from && now < s.hide_to) s.shown = false;
        else if (now >= s.hide_to) {
            s.shown = true;
            s.hide_to = s.hide_from = -1.0;
        }
    }

    // The button: a small window of its own beside the console's.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 6.0f}, ImGuiCond_FirstUseEver, {0.5f, 0.0f});
    // As wide as its button's words need, as high as what it says now: the line under the button comes and goes.
    const ImGuiStyle& style = ImGui::GetStyle();
    const float width = std::max({420.0f, ImGui::CalcTextSize(tr("АРМ ДСП / ДНЦ: hide the window")).x, ImGui::CalcTextSize(tr("АРМ ДСП / ДНЦ: open the window")).x}) +
                        2 * style.WindowPadding.x + 2 * style.FramePadding.x;
    ImGui::SetNextWindowSizeConstraints({width, 0.0f}, {width, FLT_MAX});
    if (ImGui::Begin((std::string(tr("Interlocking (АРМ ДСП / ДНЦ)")) + "###arm_console_button").c_str(), nullptr,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar)) {
        const char* label = s.shown ? tr("АРМ ДСП / ДНЦ: hide the window") : tr("АРМ ДСП / ДНЦ: open the window");
        if (ImGui::Button(label, {ImGui::GetContentRegionAvail().x, 0.0f})) {
            if (!s.workplace) s.open(server, {}, {});
            s.shown = s.workplace != nullptr && !s.shown;
        }
        if (!s.workplace && !s.error.empty()) ui::wrapped_text(trf("The console's window did not open: %s", s.error.c_str()).c_str());
        else if (!s.workplace) ui::wrapped_hint(tr("Signals, switches and routes of the server's line: a station's DSP or the DNC of a section. The server keeps the line when it is started with --signalling-line."));
        else if (!s.shown) ui::wrapped_hint(tr("The window is hidden; your seat on the line stays yours."));
    }
    ImGui::End();

    if (!s.workplace) return;
    // The tabs' order after a new layout (never inside the workplace's own windows).
    s.workplace->between_frames();
    if (!s.workplace->frame(ImGui::GetTime(), ImGui::GetIO().DeltaTime, false, s.shown)) s.shown = false;
}

} // namespace openrts::viewer

#else

namespace openrts::viewer {

class NetSession;
struct ArmConsole::Impl {};
ArmConsole::ArmConsole() = default;
ArmConsole::~ArmConsole() = default;
void ArmConsole::draw(NetSession&, const std::string&) {}
bool ArmConsole::takes_escape() const { return false; }
void ArmConsole::set_mode(bool) {}
bool ArmConsole::mode() { return false; }
void ArmConsole::load_fonts() {}

} // namespace openrts::viewer

#endif
