// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's catalogue as the Consist window shows it
// (docs/consist-editor.md, "The catalogue"): the search, the sections, and
// the cars as cards with their pictures from the side (the viewer makes
// them, Bridge::consist_car_picture; with none a card shows a plain car).
// Only the cards in view are laid out and ask for their pictures: a few
// thousand cars scroll as a few dozen. consist_catalog.hpp sorts and finds.

#include <openrts/core/vfs.hpp>
#include <openrts/editor/consist_catalog.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

class ConsistCatalogView {
public:
    struct Frame {
        const core::Vfs* vfs = nullptr;
        std::shared_ptr<const core::Vfs> held; // kept while the files are read in the background
        const std::vector<StockItem>* stock = nullptr; // list_stock's
        std::uint64_t listed = 0;                      // changes when `stock` is listed again
        const Bridge* bridge = nullptr;
        std::filesystem::path user_data; // the catalogue's and the taken cars' files go under it
    };
    // What the window puts under the cards, px (each with the room after it).
    struct Below {
        float buttons = 0.0f; // always there
        float words = 0.0f;   // there when the pane has the room for them
    };
    struct Done {
        std::optional<StockItem> chosen; // the card chosen (stays chosen)
        std::optional<StockItem> add;    // double clicked: to the train's end
        bool words = true;               // the room for Below::words was left
    };
    // The search, the sections and the cards, over the room there is less
    // what stands under them. A whole row of cards is always shown and
    // Below::buttons stay in view: a short pane first leaves no room for
    // Below::words, then lays the sections in one row that runs sideways,
    // then makes the cards' pictures smaller.
    // Called after the section's title: the cars' count stands at the right
    // end of its row.
    Done pane(const Frame& frame, const Below& below);
    // The least height of the window that holds the pane (the title over
    // it and Below::buttons in it) for all of that to be in view, as the
    // pane was last laid; 0 before it was.
    [[nodiscard]] float least_height() const { return least_height_; }
    // Once a frame after the window, the pane drawn or not: a car asked for
    // through MCP is not kept for a pane that is not drawn.
    void end_frame();
    // The width of a table's column that holds the pane with this many cards in a row.
    [[nodiscard]] static float width_for(int columns);
    // A car was taken into the consist: it goes among the latest.
    void took(const StockItem& item);
    // A card's car by its index among the catalogue's cards.
    [[nodiscard]] std::optional<StockItem> card(std::size_t index) const;

    void add_tools(mcp::Endpoint& endpoint);
    [[nodiscard]] std::string state_json() const;

private:
    void refresh(const Frame& frame);
    void find();

    StockCatalog catalog_;
    StockRecent recent_;
    const core::Vfs* listed_vfs_ = nullptr;
    std::uint64_t listed_ = ~std::uint64_t{0};
    bool recent_loaded_ = false;
    char search_[128]{};
    // -1: all; 0..5: a StockSection; 6: the cars taken lately.
    int section_ = -1;
    std::vector<std::size_t> found_;
    std::string found_key_;
    // The cars taken lately as their section shows them while it is open
    // (stock_recent_shown); the recent ones' revision they were last put
    // together at (none: the section was not open), how many times.
    std::vector<StockItem> recent_shown_;
    std::uint64_t recent_seen_ = ~std::uint64_t{0};
    std::uint64_t recent_order_ = 0;
    std::optional<std::size_t> chosen_; // a card's index
    bool show_chosen_ = false;          // scrolled to once
    std::optional<StockItem> take_next_; // taken through MCP: the next pane() gives it as a double click's
    bool shown_ = false, was_shown_ = false; // the pane drawn this frame, the last one
    int pictures_ready_ = 0, pictures_waiting_ = 0, pictures_failed_ = 0; // of the cards shown last frame
    int columns_ = 1;
    // As the pane was last laid: the sections in one row, the room left
    // for the words under the cards, the section that row last brought into
    // view, the cards' well and a whole row of them, by how much their
    // pictures are lower than by themselves, px.
    bool sections_in_row_ = false, words_ = true;
    int row_section_ = -2;
    float well_height_ = 0.0f, row_height_ = 0.0f, lower_ = 0.0f, least_height_ = 0.0f;
};

} // namespace openrts::editor
