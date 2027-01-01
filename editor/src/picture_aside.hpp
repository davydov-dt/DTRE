// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::editor {

// ImGuizmo takes a click only where no item of ImGui's is under the pointer,
// and the whole Edit picture is one (host.cpp, picture: a button, so that a
// drag keeps the mouse). While this stands the picture's button is not there
// for it; any other item over the picture still is.
class PictureAside {
public:
    explicit PictureAside(const ImGuiID picture)
        : g_(*ImGui::GetCurrentContext()), hovered_(g_.HoveredId), hovered_before_(g_.HoveredIdPreviousFrame), active_(g_.ActiveId) {
        if (picture == 0) return;
        if (hovered_ == picture) g_.HoveredId = g_.HoveredIdPreviousFrame = 0;
        if (active_ == picture) g_.ActiveId = 0;
    }
    ~PictureAside() {
        g_.HoveredId = hovered_;
        g_.HoveredIdPreviousFrame = hovered_before_;
        g_.ActiveId = active_;
    }
    PictureAside(const PictureAside&) = delete;
    PictureAside& operator=(const PictureAside&) = delete;

private:
    ImGuiContext& g_;
    ImGuiID hovered_, hovered_before_, active_;
};

} // namespace openrts::editor
