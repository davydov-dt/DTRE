// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The route's works in the game (docs/cargo.md, "Works"): single player's
// run here, by the route's own file; a network game's are as its server
// tells them. The pickups load from their stocks (CargoView), and a small
// window shows what a works by the pickup switched on makes and has.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/industry/load.hpp>
#include <openrts/industry/works.hpp>
#include <openrts/net/v2/messages.hpp>

namespace openrts::viewer {

class CargoCatalog;

class WorksView {
public:
    // nullptr: the route has none.
    [[nodiscard]] industry::WorksStocks* stocks() noexcept { return stocks_.empty() ? nullptr : &stocks_; }
    [[nodiscard]] const industry::WorksStocks* stocks() const noexcept { return stocks_.empty() ? nullptr : &stocks_; }

    // --- Single player: the route's own file's works, once its industries are known.
    void set_up(const core::Vfs& vfs, const core::VirtualPath& route, const industry::RouteIndustries& industries);
    void step(double elapsed);
    // Kept in a saved game: "" none; whether they are set up yet or not.
    [[nodiscard]] std::string save() const;
    void restore(const std::string& text);

    // --- A network game: the server's word.
    void tell(const net::v2::Works& told);

    // The window (ImGui) of these works, by their places in stocks().
    void draw_ui(const std::vector<std::size_t>& shown, const CargoCatalog& catalog) const;

private:
    industry::WorksStocks stocks_;
    bool set_up_ = false;
    std::string kept_; // restore()'s before they are set up
    double since_run_ = 0.0;
};

} // namespace openrts::viewer
