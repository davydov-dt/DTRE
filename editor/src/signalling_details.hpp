// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A station of the signalling in detail (docs/editor.md, "Signalling: in detail"): opened from the Signalling window when
// its author wants it. Its routes, tracks and sections, and, with «Everything», the flank switches, what does not clear,
// the approach, the codes in the rails, what its signals show, the author's own bans. What he sets here is an edit of the
// project's signalling.json5 (signalling_data.hpp), one step of the undo each; an edit never changes what openRTS finds,
// it stands over it and can be taken back.

#include "signalling_build.hpp"
#include "signalling_data.hpp"
#include "signalling_layers.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/signalling/author.hpp>

#include <imgui.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace openrts::editor {

struct TrackFrame;

class SignallingDetails {
public:
    enum class Page : std::uint8_t { routes, tracks, aspects, bans };

    explicit SignallingDetails(SignallingData& data) : data_(data) {}

    // The station's key ("" none): what is drawn waits for a result with its diagram.
    void choose(const std::string& station);
    [[nodiscard]] const std::string& station() const noexcept { return station_; }
    [[nodiscard]] bool on() const noexcept { return !station_.empty(); }
    [[nodiscard]] bool ready() const noexcept { return id_ != signalling::StationId::none; }
    // It has been open since the project is: the check of the lights has its layers too.
    [[nodiscard]] bool used() const noexcept { return used_; }
    void forget() { choose({}), used_ = false, everything_ = false; }
    void update(const TrackFrame& frame, const std::shared_ptr<const SignallingResult>& result);

    // The window: after the way back and the station's name; the buttons of the pages on that line where they fit.
    void draw();
    void layers_button();
    void draw_in_picture(ImVec2 pos, ImVec2 size) const;
    [[nodiscard]] const SignallingLayers& layers() const noexcept { return layers_; }

    // The host's: the lights tried out by a route; the camera taken to a place.
    std::function<void(signalling::RouteId)> try_out;
    std::function<void(const glm::dvec3& place, double distance)> go_to;

    // The work itself (the window, MCP, the tests). "": done, else why not.
    void open(Page page, bool everything);
    [[nodiscard]] Page page() const noexcept { return page_; }
    [[nodiscard]] bool everything() const noexcept { return everything_; }
    void set_layers(const SignallingLayers& layers) { layers_ = layers; }
    void set_diagram(const bool on) { diagram_wanted_ = on; }
    void look(signalling::RouteId route);
    void look(signalling::SectionId section);
    // The camera to one of them.
    void visit(signalling::RouteId route) const;
    void visit(signalling::SectionId section) const;
    [[nodiscard]] signalling::RouteId route() const noexcept { return route_; }
    [[nodiscard]] signalling::SectionId section() const noexcept { return section_; }
    void find(const std::string& text);
    [[nodiscard]] const std::vector<signalling::RouteId>& rows() const noexcept { return rows_; } // the routes found
    [[nodiscard]] std::string set_enabled(signalling::RouteId route, bool on);
    [[nodiscard]] std::string set_speed(signalling::RouteId route, std::optional<int> speed);
    [[nodiscard]] std::string set_flank(signalling::RouteId route, signalling::SwitchId sw, signalling::FlankEdit to);
    [[nodiscard]] std::string clear_route(signalling::RouteId route);
    [[nodiscard]] std::string set_use(signalling::SectionId track, std::uint8_t use);
    [[nodiscard]] std::string set_coded(signalling::SectionId track, std::optional<bool> coded);
    // `at`: in the edits' list; none: a new one.
    [[nodiscard]] std::string set_ban(const signalling::AuthorRules::Ban& ban, std::optional<std::size_t> at = std::nullopt);
    [[nodiscard]] std::string drop_ban(std::size_t at);
    // The form of a ban in the window: of one there is, or a new one's. close: was it open?
    void open_ban(std::optional<std::size_t> at);
    bool close_ban() { return std::exchange(draft_, std::nullopt).has_value(); }

    // What the pages say, as MCP gives it; `line`: of any station of the result.
    [[nodiscard]] core::json5::Value route_value(const signalling::Infrastructure& in, signalling::RouteId route, bool whole);
    [[nodiscard]] core::json5::Value section_value(const signalling::Infrastructure& in, signalling::SectionId section);
    [[nodiscard]] core::json5::Value ban_value(const signalling::Infrastructure& in, std::size_t at);
    struct Shown { // what a signal shows for routes of it: with the next signal closed, open at a reduced speed, open
        signalling::SignalId signal = signalling::SignalId::none;
        std::vector<signalling::RouteId> routes;
        signalling::Aspect closed = signalling::Aspect::red, reduced = signalling::Aspect::red, open = signalling::Aspect::red;
        bool alone = false; // past it there is no other signal: the same whatever is ahead
    };
    [[nodiscard]] static std::vector<Shown> shown_at(const signalling::Infrastructure& in, signalling::StationId station);
    // The lamps its masts have not, a line each; none where the map's lamps are not known.
    [[nodiscard]] const std::vector<std::string>& lamps_missing();
    [[nodiscard]] static bool matches(const signalling::Infrastructure& in, signalling::RouteId route, const std::string& find);

private:
    struct BanRow {
        std::size_t at = 0; // in the edits
        std::optional<signalling::AuthorRules::Ban> ban; // on the line; none: `problem`
        std::string problem;
        signalling::StationId station = signalling::StationId::none;
        signalling::AuthorEdits::Ban edit;
    };
    struct Draft { // a ban being made or changed
        signalling::AuthorRules::Ban ban;
        std::optional<std::size_t> at;
        signalling::AuthorEdits::Ban was; // the edit at `at`, as the form was opened
        std::string error;
    };
    struct Pick { // of a list too long for a plain one
        char find[64] = {};
    };
    [[nodiscard]] const signalling::Infrastructure& in() const { return *result_->line->infra; }
    [[nodiscard]] const signalling::AuthorEdits& edits();
    std::string change(const char* name, const std::function<void(signalling::AuthorEdits&)>& what);
    void refresh_rows();
    [[nodiscard]] const std::vector<BanRow>& bans();
    void draw_routes(ImVec2 room);
    void draw_tracks(ImVec2 room);
    void draw_aspects(ImVec2 room);
    void draw_bans(ImVec2 room);
    void route_table(ImVec2 size);
    void route_panel();
    void section_table(ImVec2 size);
    void section_panel();
    void ban_panel();
    void draw_diagram(ImVec2 room);
    // The table and beside it (or under it) the panel of what is chosen.
    [[nodiscard]] static bool beside_fits(ImVec2 room);
    void split(ImVec2 room, bool panel, const std::function<void(ImVec2)>& table, const std::function<void()>& beside);
    [[nodiscard]] diagram::LiveState live() const;
    // A list to choose from by its words: the number chosen, none when nothing is.
    std::optional<std::size_t> choose_one(const char* id, const std::string& now, std::size_t count, const std::function<std::string(std::size_t)>& name);
    [[nodiscard]] bool condition_row(signalling::AuthorRules::When& when); // false: it is taken off
    [[nodiscard]] static bool whole(const signalling::AuthorRules::When& when);

    SignallingData& data_;
    std::string station_;
    std::shared_ptr<const SignallingResult> result_;
    signalling::StationId id_ = signalling::StationId::none;
    const FrameState* state_ = nullptr;
    bool used_ = false;
    bool everything_ = false;
    Page page_ = Page::routes;
    std::optional<bool> diagram_wanted_; // none: where there is room
    SignallingLayers layers_{.sections = false, .occupied = true, .route = true};
    diagram::Layout layout_;
    std::map<std::uint32_t, std::vector<diagram::Point>> shapes_;
    SignallingGround ground_;
    signalling::RouteId route_ = signalling::RouteId::none;
    signalling::SectionId section_ = signalling::SectionId::none;
    bool scroll_to_ = false; // the chosen row is brought into the table's view
    char find_[96] = {};
    int kinds_ = 0; // 0 all, 1 of trains, 2 shunting
    std::vector<signalling::RouteId> rows_;
    std::uint64_t rows_seen_ = 0; // grows with them
    struct Widths { // of the routes' columns, as wide as the widest of the rows
        std::uint64_t rows = 0;
        bool everything = false;
        float font = 0.0f;
        std::array<float, 9> of{};
    } widths_;
    std::vector<signalling::SectionId> sections_;
    std::map<signalling::SectionId, bool> coded_; // the station's tracks: coded, as openRTS finds it
    std::vector<std::array<std::string, 6>> section_rows_;
    std::pair<const SignallingResult*, std::uint64_t> section_rows_of_{nullptr, ~0ull};
    // Of the chosen route: those that cannot be set with it, and why; the flank switches offered.
    signalling::RouteId apart_of_ = signalling::RouteId::none;
    std::vector<std::pair<signalling::RouteId, std::string>> apart_;
    std::vector<signalling::FlankOffer> offers_;
    std::optional<std::vector<Shown>> shown_;
    std::optional<std::vector<std::string>> missing_;
    std::size_t masts_missing_ = 0; // how many masts those are
    std::uint64_t edits_seen_ = ~0ull, bans_seen_ = ~0ull;
    const SignallingResult* bans_of_ = nullptr;
    signalling::AuthorEdits edits_;
    std::vector<BanRow> bans_;
    std::optional<Draft> draft_;
    std::map<std::string, Pick> picks_;
    std::string message_;
    std::function<void()> later_; // what a row asked: done after the rows
};

} // namespace openrts::editor
