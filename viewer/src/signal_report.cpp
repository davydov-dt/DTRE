// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "signal_report.hpp"

#include "ui_text.hpp"

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/lights.hpp>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <iterator>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#endif

namespace openrts::viewer {
namespace {

constexpr double answer_within = 20.0;
constexpr std::size_t listed = 12;

[[nodiscard]] signalling::MastLights lights_of(const std::vector<simulation::LitLight>& lit) {
    using C = simulation::LightColour;
    signalling::MastLights out;
    for (const auto& l : lit) {
        switch (l.colour) {
        case C::red: ++out.red; break;
        case C::yellow: ++(l.flashing ? out.yellow_flashing : out.yellow); break;
        case C::green: ++(l.stripe ? out.stripe : l.flashing ? out.green_flashing : out.green); break;
        case C::white: ++(l.flashing ? out.white_flashing : out.white); break;
        case C::blue: ++out.blue; break;
        case C::other: ++out.other; break;
        }
    }
    return out;
}

// What its lamps show here, in words.
[[nodiscard]] std::string shows(const simulation::SignalSystem& signals, const std::uint32_t object) {
    signalling::MastLights all;
    for (const auto head : signals.objects()[object].heads)
        if (head < signals.heads().size()) all = signalling::joined(all, lights_of(simulation::head_lights(signals.heads()[head], signals.config())));
    return signalling::lights_text(all);
}

} // namespace

void SignalReportWindow::open(const std::optional<std::uint32_t> object) {
    open_ = true;
    object_ = object;
    chosen_ = object.has_value();
    state_ = State::none;
    said_.clear();
}

void SignalReportWindow::answer(const net::v2::SignalAnswer& answer) {
    using S = net::v2::SignalAnswer::State;
    if (answer.state == S::open) return;
    state_ = answer.state == S::taken ? State::taken : State::refused;
    said_ = answer.state == S::taken ? trf("The server has written it down: %s", answer.text.c_str()) : trf("The server has not taken it: %s", answer.text.c_str());
    std::cout << trf("a wrong signal: %s", said_.c_str()) << std::endl;
}

void SignalReportWindow::draw(const double now, const bool linked, const simulation::SignalSystem* signals, const std::vector<simulation::SignalPosition>& ahead,
                              const Name& name, const Send& send) {
#ifdef OPENRTS_HAS_IMGUI
    if (!open_ || !signals) return;
    if (!chosen_ && state_ == State::none) object_ = ahead.empty() ? std::nullopt : std::optional(ahead.front().object);
    if (object_ && *object_ >= signals->objects().size()) object_.reset();
    if (state_ == State::waits && now - sent_at_ > answer_within) {
        state_ = State::refused;
        said_ = tr("the server does not answer");
    }
    const auto title = [&](const std::uint32_t object) {
        auto text = name ? name(object) : std::string();
        if (text.empty()) text = trf("Signal object %u", object);
        const auto at = std::find_if(ahead.begin(), ahead.end(), [&](const simulation::SignalPosition& p) { return p.object == object; });
        if (at != ahead.end()) text += ", " + (at->distance >= 1000.0 ? trf("in %.2f km", at->distance / 1000.0) : trf("in %.0f m", at->distance));
        return text;
    };
    const float font = ImGui::GetFontSize();
    const auto display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({(std::min)(font * 34.0f, display.x * 0.9f), 0.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    ui::keep_in_game_view("###signal_report");
    if (ImGui::Begin((std::string(tr("A wrong signal")) + "###signal_report").c_str(), &open_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        float label = 0.0f;
        for (const char* text : {tr("Signal"), tr("Shows"), tr("Should show"), tr("What is wrong")}) label = (std::max)(label, ImGui::CalcTextSize(text).x);
        label += ImGui::GetStyle().WindowPadding.x + font;
        const auto row = [&](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SameLine(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
        };
        const auto changed = [&] {
            if (state_ == State::waits) return;
            state_ = State::none;
            said_.clear();
        };
        row(tr("Signal"));
        if (ImGui::BeginCombo("##signal", object_ ? title(*object_).c_str() : tr("choose a signal"), ImGuiComboFlags_HeightLarge)) {
            for (std::size_t i = 0; i < ahead.size() && i < listed; ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(title(ahead[i].object).c_str(), object_ && *object_ == ahead[i].object)) {
                    changed();
                    object_ = ahead[i].object;
                    chosen_ = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (object_) {
            row(tr("Shows"));
            ImGui::TextUnformatted(shows(*signals, *object_).c_str());
        } else {
            ui::wrapped_hint(tr("No signal ahead: choose it on the map."));
        }
        const auto& aspects = signalling::case_aspects();
        const auto aspect = [&](const int i) { return i == 0 ? std::string(tr("I do not know")) : signalling::aspect_text(aspects[static_cast<std::size_t>(i - 1)]); };
        row(tr("Should show"));
        if (ImGui::BeginCombo("##expected", aspect(expected_).c_str(), ImGuiComboFlags_HeightLarge)) {
            for (int i = 0; i <= static_cast<int>(aspects.size()); ++i)
                if (ImGui::Selectable(aspect(i).c_str(), i == expected_)) {
                    changed();
                    expected_ = i;
                }
            ImGui::EndCombo();
        }
        row(tr("What is wrong"));
        if (ImGui::InputText("##words", words_, sizeof words_)) changed();
        // Its item of the track database: a head's that stands on the track.
        std::uint32_t item = 0;
        if (object_)
            for (const auto head : signals->objects()[*object_].heads)
                if (head < signals->heads().size() && signals->heads()[head].placed && item == 0) item = signals->heads()[head].track_item;
        ImGui::BeginDisabled(!linked || item == 0 || state_ == State::waits || state_ == State::taken);
        bool go = ImGui::Button(tr("Report it"));
        ImGui::EndDisabled();
        if (asked_words_ && linked && item != 0) {
            std::snprintf(words_, sizeof words_, "%s", asked_words_->c_str());
            asked_words_.reset();
            go = true;
        }
        if (go) {
            net::v2::SignalReport report{.item = item, .words = signalling::case_words(words_)};
            if (expected_ > 0) report.expected = std::string(signalling::aspect_key(aspects[static_cast<std::size_t>(expected_ - 1)]));
            if (send && send(report)) {
                state_ = State::waits;
                said_ = tr("Sent, the server is writing it down...");
                sent_at_ = now;
            }
        }
        if (!said_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, state_ == State::refused ? IM_COL32(240, 90, 80, 255) : IM_COL32(110, 210, 120, 255));
            ui::wrapped_text(said_.c_str());
            ImGui::PopStyleColor();
        }
        if (!linked) ui::wrapped_hint(tr("No server that takes such reports."));
    }
    ImGui::End();
#else
    (void)now, (void)linked, (void)signals, (void)ahead, (void)name, (void)send;
#endif
}

} // namespace openrts::viewer
