// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <future>
#include <memory>

#include <openrts/core/virtual_path.hpp>

namespace openrts::core {
class Vfs;
}

namespace openrts::viewer {

// The route's objects whose model is found nowhere (testers 2026-12-20:
// objects carried from one route to another in TSRE came without their
// shapes, and neither RTS nor openRTS drew them or said a word). Once the
// route is loaded every tile is walked in the background; the objects go to
// missing_models_<route>.txt in the user data folder, with the installed
// routes the model is found in and the textures it needs there, and one line
// goes to the log. None: an old list of the route is removed.
class MissingModels {
public:
    MissingModels(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route);
    ~MissingModels();
    MissingModels(const MissingModels&) = delete;
    MissingModels& operator=(const MissingModels&) = delete;

private:
    std::shared_ptr<std::atomic<bool>> stop_;
    std::future<void> job_;
};

} // namespace openrts::viewer
