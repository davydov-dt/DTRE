// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "tape_handin.hpp"

#include "ui_text.hpp"
#include "viewer_state.hpp"

#include <openrts/tape/archive.hpp>
#include <openrts/tape/files.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <system_error>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/tape/report_view.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#endif

namespace openrts::viewer {
namespace {

namespace fs = std::filesystem;
using net::v2::TapeAnswer;

// The pieces no more often than this: 32 KB each, a quarter of a megabyte
// a second at most, so the voice and the trains' positions are not behind it.
constexpr double piece_every = 0.12;
// A server that is there answers a piece at once, a tape in the queue soon.
constexpr double answer_within = 60.0;
constexpr double decoded_within = 180.0;

std::optional<bool> network_tape_value;

// On a thread: the zip made beside the tape, read, removed.
[[nodiscard]] TapeHandIn::Tape::Packed pack(const fs::path& file) {
    TapeHandIn::Tape::Packed out;
    const auto zip = file.parent_path() / tape::from_utf8("." + tape::utf8(tape::archive_name(file)));
    if (tape::pack_tape(file, zip, out.error)) {
        std::ifstream in(zip, std::ios::binary);
        out.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (out.bytes.empty()) out.error = trf("The file cannot be read: %s", tape::utf8(zip).c_str());
        else if (out.bytes.size() > tape::archive_most) out.error = tr("the tape is too long for the server");
    }
    std::error_code error;
    fs::remove(zip, error);
    return out;
}

[[nodiscard]] std::string name_of(const TapeHandIn::Tape& t) { return tape::utf8(t.file.filename()); }

void refuse(TapeHandIn::Tape& t, std::string why) {
    t.stage = TapeHandIn::Stage::refused;
    t.why = std::move(why);
    t.bytes = {};
    std::cout << trf("tape: %s: not decoded: %s", name_of(t).c_str(), t.why.c_str()) << std::endl;
}

} // namespace

bool network_tape() {
    if (!network_tape_value) network_tape_value = remembered("network_tape").value_or("1") != "0";
    return *network_tape_value;
}

void set_network_tape(const bool on) {
    network_tape_value = on;
    remember("network_tape", on ? "1" : "0");
}

TapeHandIn::Tape* TapeHandIn::of(const fs::path& file) {
    const auto it = std::find_if(tapes_.begin(), tapes_.end(), [&](const Tape& t) { return t.file == file; });
    return it == tapes_.end() ? nullptr : &*it;
}

void TapeHandIn::add(const fs::path& file, const double way) {
    if (of(file)) return;
    Tape t;
    t.file = file;
    t.way = way;
    tapes_.push_back(std::move(t));
}

void TapeHandIn::hand_in(const fs::path& file) {
    auto* t = of(file);
    if (!t) {
        add(file, 0.0);
        t = &tapes_.back();
    }
    t->shown = true;
    if (t->stage != Stage::ready && t->stage != Stage::refused) return;
    t->stage = Stage::packing;
    t->why.clear();
    t->id = 0;
    t->next = 0;
    t->waits = false;
    t->packing = std::async(std::launch::async, pack, file);
}

void TapeHandIn::step(const double now, const bool linked, const Send& send) {
    bool sending = false; // one at a time, in the order asked
    for (auto& t : tapes_) {
        if (t.stage == Stage::packing && t.packing.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto packed = t.packing.get();
            if (!packed.error.empty()) {
                refuse(t, std::move(packed.error));
                continue;
            }
            t.bytes = std::move(packed.bytes);
            t.stage = Stage::sending;
            std::cout << trf("tape: %s is handed in for decoding, %zu KB", name_of(t).c_str(), t.bytes.size() / 1024) << std::endl;
        }
        if (!linked) {
            // The connection broke: what it had of the tape is lost with it.
            if (t.stage == Stage::decoding) t.stage = Stage::sending;
            t.id = 0;
            t.waits = false;
            continue;
        }
        if (t.stage == Stage::decoding && now - t.asked_at > decoded_within) refuse(t, tr("the server does not answer"));
        if (t.stage != Stage::sending || sending) continue;
        sending = true;
        if (t.id == 0) {
            t.id = ++last_id_;
            t.next = 0;
            t.waits = false;
        }
        if (t.waits) {
            if (now - t.asked_at > answer_within) refuse(t, tr("the server does not answer"));
            continue;
        }
        if (now < send_at_ || t.next >= t.bytes.size()) continue;
        if (!send({.tape = t.id, .total = t.bytes.size(), .offset = t.next, .data = t.bytes.substr(static_cast<std::size_t>(t.next), net::v2::tape_part_most)})) continue;
        t.waits = true;
        t.asked_at = now;
        send_at_ = now + piece_every;
    }
}

void TapeHandIn::answer(const TapeAnswer& a, const double now) {
    for (auto& t : tapes_) {
        if (t.id == 0 || t.id != a.tape || (t.stage != Stage::sending && t.stage != Stage::decoding)) continue;
        t.asked_at = now;
        switch (a.state) {
        case TapeAnswer::State::go_on:
            t.next = std::min<std::uint64_t>(a.next, t.bytes.size());
            t.waits = false;
            break;
        case TapeAnswer::State::taken: t.stage = Stage::decoding; break; // the bytes stay: sent again if the link breaks now
        case TapeAnswer::State::decoded:
            if (tape::report_from(a.text, t.report).empty()) {
                t.stage = Stage::decoded;
                t.bytes = {};
                std::cout << trf("tape: %s is decoded: %s", name_of(t).c_str(), tape::report_verdict(t.report).c_str()) << std::endl;
            } else {
                refuse(t, tr("the server's answer cannot be read"));
            }
            break;
        case TapeAnswer::State::refused: refuse(t, a.text); break;
        }
    }
}

float TapeHandIn::sent(const Tape& t) noexcept {
    if (t.stage == Stage::decoding || t.stage == Stage::decoded) return 1.0f;
    return t.bytes.empty() ? 0.0f : static_cast<float>(static_cast<double>(t.next) / static_cast<double>(t.bytes.size()));
}

std::string TapeHandIn::stage_text(const Tape& t) {
    switch (t.stage) {
    case Stage::ready: return t.way > 0.0 ? trf("%.1f km", t.way / 1000.0) : std::string();
    case Stage::packing:
    case Stage::sending: return trf("being sent: %.0f %%", sent(t) * 100.0f);
    case Stage::decoding: return tr("being decoded");
    case Stage::decoded: return tape::report_verdict(t.report);
    case Stage::refused: return trf("not taken: %s", t.why.c_str());
    }
    return {};
}

std::optional<fs::path> TapeHandIn::draw(const bool linked, const bool trip_over) {
    std::optional<fs::path> on_paper;
#ifdef OPENRTS_HAS_IMGUI
    if (linked && trip_over) {
        for (auto& t : tapes_) {
            if (t.shown || t.stage != Stage::ready) continue;
            t.shown = true;
            open_ = true;
        }
    }
    if (!open_) return on_paper;
    const float font = ImGui::GetFontSize();
    const auto display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({(std::min)(font * 44.0f, display.x * 0.9f), (std::min)(font * 24.0f, display.y * 0.8f)}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    ui::keep_in_game_view("###tape_handin");
    if (!ImGui::Begin(tr("The tape for decoding###tape_handin"), &open_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        return on_paper;
    }
    if (tapes_.empty()) ImGui::TextUnformatted(tr("No tapes yet."));
    std::optional<fs::path> asked;
    for (std::size_t k = tapes_.size(); k-- > 0;) {
        auto& t = tapes_[k];
        ImGui::PushID(static_cast<int>(k));
        const auto name = tape::tape_label(tape::utf8(t.file.filename()));
        // Several: the newest open, the rest under their names.
        const bool open = tapes_.size() == 1 || ImGui::CollapsingHeader((name + ": " + stage_text(t) + "###tape").c_str(),
                                                                         k + 1 == tapes_.size() ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
        if (open) {
            if (tapes_.size() == 1) ui::wrapped_text((t.way > 0.0 ? name + ", " + trf("%.1f km", t.way / 1000.0) : name).c_str());
            switch (t.stage) {
            case Stage::ready:
            case Stage::refused:
                if (t.stage == Stage::refused) ui::wrapped_text(stage_text(t).c_str());
                ImGui::BeginDisabled(!linked);
                if (ImGui::Button(t.stage == Stage::refused ? tr("Send again") : tr("Send for decoding"))) asked = t.file;
                ImGui::EndDisabled();
                ui::same_line_for(tr("Show the tape"));
                if (ImGui::Button(tr("Show the tape"))) on_paper = t.file;
                if (t.stage == Stage::ready) ui::wrapped_hint(tr("You and the server's host see what is found."));
                break;
            case Stage::packing:
            case Stage::sending: ImGui::ProgressBar(sent(t), {-1.0f, 0.0f}, stage_text(t).c_str()); break;
            case Stage::decoding: ImGui::TextUnformatted(stage_text(t).c_str()); break;
            case Stage::decoded:
                if (ImGui::Button(tr("Show the tape"))) on_paper = t.file;
                tape::draw_report(t.report, facts_, tapes_.size() == 1 ? 0.0f : font * 14.0f);
                break;
            }
        }
        ImGui::PopID();
    }
    ImGui::End();
    if (asked) hand_in(*asked);
#else
    (void)linked;
    (void)trip_over;
#endif
    return on_paper;
}

} // namespace openrts::viewer
