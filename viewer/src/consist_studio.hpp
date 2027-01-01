// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's pictures of its train (docs/consist-editor.md, "The
// 3D view"; editor::Bridge::consist_view): the consist's cars as the game
// draws them standing (their own models on the rails, pantographs down,
// doors shut, hoses joined inside the train), on a straight track in a
// studio: a soft light, their shadow on the floor. Two pictures: the train
// from its side, flat (the window's strip: a pixel is a place along the
// train), and round a point of it (the Studio window).
//
// No route is needed: only the game's files. The models are the studio's
// own (a ModelRenderer and a ModelLibrary of its own, so the game's frame
// and its passes stay as they are), loaded in the background; until a
// car's model is in, an even shape of its length stands in its place, and
// stays there when the model is missing. A picture is drawn again only
// when something in it changed. close() lets everything go.

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include <webgpu/webgpu.h>

#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>

namespace openrts::viewer {

class ConsistStudio {
public:
    explicit ConsistStudio(WGPUDevice device);
    ~ConsistStudio();
    ConsistStudio(const ConsistStudio&) = delete;
    ConsistStudio& operator=(const ConsistStudio&) = delete;

    // The window's ask while it is built: what to show; the picture as of
    // the last drawing (the one asked for is drawn by draw() before the
    // windows are). `vfs`: the game's files (null: no picture).
    [[nodiscard]] editor::ConsistViewShown view(const editor::ConsistViewAsk& ask, std::shared_ptr<const core::Vfs> vfs);
    // Once a frame after the windows are built, before they are drawn:
    // models taken in, the pictures asked for this frame drawn where they
    // changed (its own commands, submitted here).
    void draw();
    // The project's data of cars (editor::Bridge::car_companions): the
    // cars whose data changed are read again. `route`: its built route.
    void set_companions(const std::map<std::string, std::string>& companions, const std::string& route);
    // Everything let go: the pictures, the models, their textures.
    void close();
    // The card's memory held now, bytes (0 after close()).
    [[nodiscard]] std::uint64_t memory() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
