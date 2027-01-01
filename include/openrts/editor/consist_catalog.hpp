// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's catalogue of cars (docs/consist-editor.md, "The
// catalogue"): every car there is as a card, sorted into sections by what
// its file says (an engine's type; a wagon's), found by the words of its
// file's name, its folder or its name for people, and the cars taken
// lately. The files are read in the background, a few thousand of them;
// what was read is kept in a file of the user's data folder, so the next
// start reads only the files that changed. No ImGui here: the window, MCP
// and the tests reach all of it.

#include <openrts/core/vfs.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/formats/rolling_stock.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace openrts::editor {

// A car's path as its card is dragged (stock_item_of gives the car back):
// TRAINS/TRAINSET/<folder>/<name>.eng or .wag.
[[nodiscard]] std::string stock_card_path(const StockItem& item);

// A car's section, from its file.
enum class StockSection : std::uint8_t { electric, diesel, steam, passenger, freight, other };
inline constexpr std::size_t stock_section_count = 6;
// A section's name for MCP and files ("electric" ...); the section of a name.
[[nodiscard]] const char* stock_section_name(StockSection section) noexcept;
[[nodiscard]] std::optional<StockSection> stock_section_of(std::string_view name) noexcept;

struct StockCard {
    StockItem item;
    // Till its file is read: `other`.
    StockSection section = StockSection::other;
    bool read = false;   // its file was read
    bool known = false;  // read, or tried and not read
    std::string title;   // the file's Name, for people ("" none)
    float length = 0.0f; // m
    float mass = 0.0f;   // kg
};

// An engine by its type; a wagon by its kind; what says neither: other.
[[nodiscard]] StockSection stock_section(const formats::WagonDefinition& car) noexcept;
// What a car's file says, for its card.
[[nodiscard]] StockCard stock_card(const core::Vfs& vfs, const StockItem& item);

struct StockFilter {
    // Words: a card has every one of them in its file's name, its folder or its title (no case).
    std::string search;
    // None: every section.
    std::optional<StockSection> section;
};

class StockCatalog {
public:
    StockCatalog();
    ~StockCatalog();
    StockCatalog(const StockCatalog&) = delete;
    StockCatalog& operator=(const StockCatalog&) = delete;

    // The cars there are (list_stock's, in its order): their files are read
    // in the background. `cache`: the file what is read is kept in ("" none);
    // a car whose file is as it was when the cache was written is not read
    // again. Set again (the files published anew): the cards known stay as
    // they are, and of them only those whose files changed are read again.
    void set(std::shared_ptr<const core::Vfs> vfs, std::vector<StockItem> stock, std::filesystem::path cache = {});
    // Once a frame: takes in what was read since. True: cards changed.
    bool poll();
    // Till every file is read (tests, MCP).
    void wait();

    [[nodiscard]] const std::vector<StockCard>& cards() const noexcept { return cards_; }
    [[nodiscard]] std::size_t known() const noexcept { return known_; }
    [[nodiscard]] bool reading() const noexcept { return known_ < cards_.size(); }
    // Grows whenever cards() change.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    // How many cards each section has (by StockSection).
    [[nodiscard]] std::array<std::size_t, stock_section_count> counts() const;
    // The cards a filter leaves, in their order: indices into cards(), at most `limit`.
    [[nodiscard]] std::vector<std::size_t> find(const StockFilter& filter, std::size_t limit) const;
    [[nodiscard]] std::optional<std::size_t> index_of(const StockItem& item) const;
    // How many files the last set() took from the cache, and read itself (so far).
    [[nodiscard]] std::size_t from_cache() const noexcept { return from_cache_; }

private:
    struct Work;
    void stop();

    std::vector<StockCard> cards_;
    std::vector<std::string> folded_; // each card's searched text, case folded
    std::vector<std::string> stamps_; // each known card's file as it was read ("" not yet)
    std::unordered_map<std::string, std::size_t> places_; // each car's card (index_of in a step)
    std::size_t known_ = 0, from_cache_ = 0;
    std::uint64_t revision_ = 0;
    std::unique_ptr<Work> work_;
};

// The cars taken lately, the latest first, kept in a file of the user's
// data folder.
class StockRecent {
public:
    static constexpr std::size_t most = 24;
    // Reads the file (none: nothing taken yet); add() writes it.
    void load(std::filesystem::path file);
    void add(const StockItem& item);
    [[nodiscard]] const std::vector<StockItem>& items() const noexcept { return items_; }
    // Grows with every add() and load().
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

private:
    std::filesystem::path file_;
    std::vector<StockItem> items_;
    std::uint64_t revision_ = 0;
};
// The cars taken lately as a list that stays open shows them: `shown`
// keeps its order (the card under the mouse stays the same car when one is
// taken), before it the cars of `recent` it has not got, without those
// `recent` has no longer.
[[nodiscard]] std::vector<StockItem> stock_recent_shown(const std::vector<StockItem>& shown, const std::vector<StockItem>& recent);

// A file written whole: beside it under a name of this process's own, then
// put in its place. A reader never sees half a file, two editors do not
// write through each other, a disk that is full leaves the old file. False:
// not written. (The catalogue's files and its cards' pictures.)
bool write_whole_file(const std::filesystem::path& file, std::string_view bytes);
// What such writing cut short left beside `file` an hour ago or more goes.
void drop_left_beside(const std::filesystem::path& file);

} // namespace openrts::editor
