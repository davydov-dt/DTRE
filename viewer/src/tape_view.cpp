// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "tape_view.hpp"

#include "key_layout.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#endif

namespace openrts::viewer {

void TapeView::show(const std::filesystem::path& tape) {
    open_ = true;
#ifdef OPENRTS_HAS_IMGUI
    viewer_.open(tape);
#else
    (void)tape;
#endif
}

void TapeView::draw(const std::filesystem::path& rolling, const std::filesystem::path& rts_root,
                    const std::function<void(const std::filesystem::path&)>& hand_in) {
    rolling_ = rolling;
#ifdef OPENRTS_HAS_IMGUI
    if (!open_) return;
    tape::ViewHost host;
    host.own_folder = user_data_directory() / "RTS_TAPES";
    host.rts_root = rts_root;
    host.rolling = rolling;
    host.hand_in = hand_in;
    host.rules_file = user_data_directory() / "tape-rules.json5";
    host.no_tapes_hint = trf("No tapes yet: %s starts one on the locomotive driven; the files are in %s.", tape_key_name(),
                             tape::utf8(host.own_folder).c_str());

    ImGui::SetNextWindowSize(ImVec2(1150.0f, 640.0f), ImGuiCond_FirstUseEver);
    // The wheel is the paper's (its scale), not the window's.
    ui::keep_in_game_view("###tape_view"); // in the map editor: inside the game's picture
    if (!ImGui::Begin(tr("Speed recorder tape (Ctrl+F9)###tape_view"), &open_,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }
    viewer_.draw(host);
    ImGui::End();
#else
    (void)rts_root;
    (void)hand_in;
#endif
}

std::string TapeView::report() const {
#ifdef OPENRTS_HAS_IMGUI
    return viewer_.report(rolling_);
#else
    return "no tape";
#endif
}

} // namespace openrts::viewer
