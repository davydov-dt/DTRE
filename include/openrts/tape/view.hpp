// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <openrts/simulation/tape.hpp>
#include <openrts/tape/analysis.hpp>
#include <openrts/tape/files.hpp>
#include <openrts/tape/journal.hpp>
#include <openrts/tape/profile.hpp>
#include <openrts/tape/table.hpp>

// A tape drawn as a speed recorder's paper (docs/tape.md, "The tape
// window"), in the manner of the 3СЛ-2М: the speed and the limit in force,
// the time pen's ten-minute teeth, the cab signal, the brake pressures and
// the brake journal's events, the track's profile, the path and the
// kilometre posts; the values of the line under the cursor; the summary;
// below it the automatic analysis, the table of the lines and the rules.
// One drawing for the game's window (Ctrl+F9, viewer/src/tape_view.cpp) and
// openrts-tape.exe (tools/tape-view), into the current ImGui window.
namespace openrts::tape {

// What the program around it gives.
struct ViewHost {
    std::filesystem::path own_folder; // openRTS's RTS_TAPES
    std::filesystem::path rts_root;   // the RTS installation (its RTS_TAPES listed too), may be empty
    std::filesystem::path rolling;    // the tape the game writes now (empty: none known)
    std::string no_tapes_hint;        // shown when there is no tape at all
    std::filesystem::path rules_file; // tape-rules.json5 (empty: the built-in rules only)
    // Where the table's CSV goes: the person's choice (nullopt: cancelled),
    // from the suggested path. Unset: the suggested path itself.
    std::function<std::optional<std::filesystem::path>(const std::filesystem::path&)> choose_export;
    // "Open a file…" (unset: no such button).
    std::function<std::optional<std::filesystem::path>()> choose_open;
    // "Send for decoding" for the tape shown, not the one rolling (a network
    // game whose server takes tapes; unset: no such button).
    std::function<void(const std::filesystem::path&)> hand_in;
    bool standalone = false; // the program of its own: the list rescanned now and then
};

enum class Panel : std::uint8_t { findings, table, rules };

class TapeViewer {
public:
    // A tape to show (dropped, from the command line, the list): its
    // journal (_openrts.csv) opens its tape, a tape handed in for decoding
    // (_trainlog.zip) is unpacked into the system's temporary folder.
    void open(const std::filesystem::path& file);
    // Into the current ImGui window.
    void draw(const ViewHost& host);
    // The tape shown, as text (the game's --capture-tape).
    [[nodiscard]] std::string report(const std::filesystem::path& rolling) const;

    // The panels under the paper (the analysis, the table, the rules).
    void show_panels(bool on) noexcept { panels_ = on; }
    [[nodiscard]] bool panels_shown() const noexcept { return panels_; }
    void set_panel(Panel panel) noexcept { panel_ = panel; panel_asked_ = true; }
    void set_by_time(bool on) noexcept;
    // The kind of traffic the rules take the tape for: chosen (a tape
    // without the brake journal's, RTS's), or unknown for the journal's.
    void set_kind(TrainKind kind);
    [[nodiscard]] TrainKind kind() const noexcept { return kind_; }
    // The line chosen, the paper centred on it (the table's row, a finding).
    void select_line(std::size_t line);
    // The columns hidden ("id,id"), kept by the program between runs.
    [[nodiscard]] std::string hidden_columns() const;
    void set_hidden_columns(const std::string& ids);

    // Reads the file now (the program's checks without a window).
    void load(const std::filesystem::path& rules_file);
    [[nodiscard]] bool has_tape() const noexcept { return reader_.has_value(); }
    // The tape shown (empty: none).
    [[nodiscard]] std::filesystem::path path() const { return reader_ ? reader_->path() : std::filesystem::path(); }
    [[nodiscard]] const std::vector<simulation::TapeRecord>& records() const;
    [[nodiscard]] const std::vector<Finding>& findings() const noexcept { return findings_; }
    [[nodiscard]] const std::vector<Rule>& rules() const noexcept { return rules_; }
    [[nodiscard]] const TapeProfile& profile() const noexcept { return profile_; }
    [[nodiscard]] bool has_journal() const noexcept { return journal_ && journal_->readable(); }
    // A line per finding: "1  19:30:29  812 км пк 3  Экстренное торможение (openRTS): ...".
    [[nodiscard]] std::string findings_text() const;
    bool export_table(const std::filesystem::path& file, std::string& error) const;

private:
    enum class Axis : unsigned char { path, time };

    void scan(const ViewHost& host);
    void select(const std::filesystem::path& path, bool rolling);
    void refresh();
    void recompute();
    void load_rules_file(const std::filesystem::path& file);
    void reanalyse();
    void draw_bar(const ViewHost& host);
    void draw_paper(float height);
    void draw_values(std::size_t line) const;
    void draw_panels(const ViewHost& host);
    void draw_findings();
    void draw_table(const ViewHost& host);
    void draw_rules();
    [[nodiscard]] double axis_at(std::size_t line) const;
    [[nodiscard]] double axis_end() const;
    [[nodiscard]] double& scale() noexcept { return axis_ == Axis::path ? metres_px_ : seconds_px_; }
    [[nodiscard]] std::size_t line_at(double axis) const;
    [[nodiscard]] std::string kind_text() const;
    void draw_kind();

    std::vector<TapeEntry> entries_;
    bool scanned_ = false;
    double scanned_at_ = -1e9;
    std::filesystem::path rolling_;  // the last frame's
    std::filesystem::path rts_root_; // the last frame's
    std::filesystem::path rules_path_;
    bool rules_loaded_ = false;

    std::optional<simulation::TapeReader> reader_;
    std::optional<JournalReader> journal_;
    std::vector<double> distances_;
    simulation::TapeSummary summary_{};
    TapeProfile profile_;
    std::vector<JournalEvent> events_;
    std::vector<std::size_t> journal_by_line_;
    // The kind of traffic: the journal's (with what told it), the one
    // chosen, the one the rules take (kind_).
    TrainKind journal_kind_ = TrainKind::unknown;
    std::string journal_kind_by_;
    std::uint32_t train_number_ = 0;
    std::optional<TrainKind> kind_chosen_;
    TrainKind kind_ = TrainKind::unknown;
    std::vector<Rule> rules_;
    std::vector<std::string> rules_errors_;
    bool rules_file_found_ = false;
    std::vector<Finding> findings_;
    // The table's rows (references to the members above; made anew with them).
    std::optional<TableData> table_;
    std::size_t summarized_ = SIZE_MAX;         // records in the figures
    std::size_t journal_summarized_ = SIZE_MAX; // journal rows in them
    double refreshed_at_ = -1e9;
    double grew_at_ = -1e9; // when lines last came (the file is being written)

    Axis axis_ = Axis::path;
    double metres_px_ = 0.25;
    double seconds_px_ = 1.0;
    double offset_ = 0.0;
    bool follow_ = true;
    bool fit_ = false;
    std::size_t hovered_ = SIZE_MAX;
    std::size_t selected_ = SIZE_MAX;
    std::size_t center_on_ = SIZE_MAX; // the paper centred on this line next frame
    bool scroll_table_ = false;        // the table scrolled to selected_ next frame
    std::size_t finding_ = SIZE_MAX;   // the finding chosen
    bool dragged_ = false;

    bool panels_ = false;
    Panel panel_ = Panel::findings;
    bool panel_asked_ = false;
    std::vector<bool> shown_;      // the table's columns
    bool shown_dirty_ = true;      // shown_ to be given to ImGui
    std::string export_status_;
    bool export_failed_ = false;
    std::string rules_status_;
};

} // namespace openrts::tape
