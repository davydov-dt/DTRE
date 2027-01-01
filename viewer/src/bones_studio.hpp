// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The graph window's preview (docs/graph-editor.md; editor::Bridge::
// bones_view): one model with bones on a floor, standing as the graph has it
// now. The editor plays the graph; only the picture is made here, by a
// ModelRenderer and a ModelLibrary of its own, as the consist's pictures are
// (consist_studio.hpp): the game's frame stays as it is. close() lets
// everything go a few seconds on, when nothing was asked for since.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <webgpu/webgpu.h>

#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>

namespace openrts::viewer {

class BonesStudio {
public:
    explicit BonesStudio(WGPUDevice device);
    ~BonesStudio();
    BonesStudio(const BonesStudio&) = delete;
    BonesStudio& operator=(const BonesStudio&) = delete;

    // The game's people; the bones and the clips of one. On any thread.
    [[nodiscard]] static std::vector<editor::BonesModel> people(const core::Vfs& vfs);
    [[nodiscard]] static std::shared_ptr<const anim::Rig> rig(const core::Vfs& vfs, const std::string& id, std::string& error);

    // What to show, asked while the windows are built; the picture is the
    // last one drawn, this one is drawn by draw() before the windows are.
    [[nodiscard]] editor::BonesViewShown view(const editor::BonesViewAsk& ask, std::shared_ptr<const core::Vfs> vfs);
    void draw();
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
