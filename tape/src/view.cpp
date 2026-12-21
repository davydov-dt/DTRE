#include <openrts/tape/view.hpp>

#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string_view>
#include <system_error>

namespace openrts::tape {
namespace {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

// One ink over the lines: in a pixel column a stroke from the least to the
// most there (a standing train by the path, a long tape seen whole); a NaN
// lifts the pen. Drawn in pieces ImGui's 16-bit indices hold.
class Pen {
public:
    Pen(ImDrawList* list, const ImU32 colour, const float thickness) : list_(list), colour_(colour), thickness_(thickness) {}
    ~Pen() { finish(); }
    Pen(const Pen&) = delete;
    Pen& operator=(const Pen&) = delete;

    void to(const float x, const float y) {
        if (!std::isfinite(y)) {
            lift();
            return;
        }
        const int column = static_cast<int>(std::floor(x));
        if (open_ && column == column_) {
            low_ = (std::min)(low_, y);
            high_ = (std::max)(high_, y);
            last_ = y;
            ++count_;
            return;
        }
        close_column();
        open_ = true;
        column_ = column;
        x_ = x;
        first_ = low_ = high_ = last_ = y;
        count_ = 1;
    }
    void lift() {
        close_column();
        stroke();
        points_.clear();
    }
    void finish() { lift(); }

private:
    void close_column() {
        if (!open_) return;
        open_ = false;
        put({x_, first_});
        if (count_ > 1) {
            put({x_, low_});
            put({x_, high_});
            put({x_, last_});
        }
    }
    void put(const ImVec2 p) {
        if (!points_.empty() && points_.back().x == p.x && points_.back().y == p.y) return;
        points_.push_back(p);
        if (points_.size() >= 1000) {
            stroke();
            const ImVec2 last = points_.back();
            points_.clear();
            points_.push_back(last);
        }
    }
    void stroke() {
        if (points_.size() >= 2) {
            list_->AddPolyline(points_.data(), static_cast<int>(points_.size()), colour_, ImDrawFlags_None, thickness_);
        } else if (points_.size() == 1) {
            list_->AddCircleFilled(points_.front(), thickness_, colour_, 6);
        }
    }

    ImDrawList* list_;
    ImU32 colour_;
    float thickness_;
    std::vector<ImVec2> points_;
    bool open_ = false;
    int column_ = 0;
    float x_{}, first_{}, low_{}, high_{}, last_{};
    std::size_t count_ = 0;
};

// The paper and its inks.
constexpr ImU32 paper = IM_COL32(246, 240, 224, 255);
constexpr ImU32 grid_minor = IM_COL32(228, 210, 200, 255);
constexpr ImU32 grid_major = IM_COL32(206, 165, 152, 255);
constexpr ImU32 print = IM_COL32(95, 70, 60, 255);
constexpr ImU32 ink_speed = IM_COL32(56, 36, 130, 255);
constexpr ImU32 ink_limit = IM_COL32(205, 36, 36, 255);
constexpr ImU32 ink_over = IM_COL32(242, 0, 0, 255);
constexpr ImU32 ink_time = IM_COL32(45, 45, 45, 255);
constexpr ImU32 ink_pipe = IM_COL32(26, 84, 176, 255);
constexpr ImU32 ink_cylinder = IM_COL32(170, 74, 20, 255);
constexpr ImU32 ink_independent = IM_COL32(227, 140, 38, 255);
constexpr ImU32 ink_equalising = IM_COL32(115, 115, 115, 255);
constexpr ImU32 ink_event = IM_COL32(60, 90, 150, 255);
constexpr ImU32 ink_event_other = IM_COL32(140, 130, 125, 255);
constexpr ImU32 ink_height = IM_COL32(90, 60, 30, 255);
constexpr ImU32 ink_rise = IM_COL32(214, 150, 110, 255);
constexpr ImU32 ink_fall = IM_COL32(130, 185, 140, 255);
constexpr ImU32 ink_level = IM_COL32(215, 208, 200, 255);
constexpr ImU32 ink_note = IM_COL32(120, 120, 120, 255);
constexpr ImU32 ink_remark = IM_COL32(215, 140, 0, 255); // a lighter one (Severity::warning)
constexpr ImU32 cursor_line = IM_COL32(0, 0, 0, 120);
constexpr ImU32 chosen_line = IM_COL32(20, 90, 220, 220);
constexpr ImU32 chosen_span = IM_COL32(20, 90, 220, 36);

struct Lamp {
    ImU32 top, bottom;
};
[[nodiscard]] Lamp lamp(const std::uint32_t aspect) {
    constexpr ImU32 green = IM_COL32(40, 160, 70, 255), yellow = IM_COL32(236, 190, 30, 255), red = IM_COL32(212, 40, 40, 255),
                    white = IM_COL32(252, 252, 252, 255), none = IM_COL32(222, 206, 200, 255), other = IM_COL32(190, 190, 190, 255);
    switch (aspect) {
    case 0: return {none, none};
    case 1: return {red, yellow};
    case 2: return {white, white};
    case 3:
    case 4:
    case 5: return {yellow, yellow};
    case 6:
    case 7: return {green, green};
    case 8: return {red, red};
    default: return {other, other};
    }
}

// A step for the marks: the first that leaves `pixels` between them.
[[nodiscard]] double mark_step(const double scale, const double pixels, const std::initializer_list<double> steps) {
    for (const double step : steps)
        if (step * scale >= pixels) return step;
    return *(steps.end() - 1);
}

[[nodiscard]] ImU32 event_ink(const EventKind kind) {
    if (is_emergency(kind)) return ink_over;
    switch (kind) {
    case EventKind::valve:
    case EventKind::ep:
    case EventKind::independent:
    case EventKind::emergency_off: return ink_event;
    default: return ink_event_other;
    }
}

// Written in the last seconds: being written (a game's tape rolling).
[[nodiscard]] bool written_lately(const fs::path& path) {
    std::error_code error;
    const auto when = fs::last_write_time(path, error);
    if (error) return false;
    return fs::file_time_type::clock::now() - when < std::chrono::seconds(15);
}

[[nodiscard]] const char* source_text(const RuleSource source) {
    return source == RuleSource::testers ? tr("by the testers' data") : tr("openRTS's own");
}

// Whose rule, and whether its thresholds wait for the testers' data (or,
// for the tape's kind of train, may yet change).
[[nodiscard]] std::string whose_text(const Rule& rule, const TrainKind kind) {
    std::string out = source_text(rule.source);
    if (rule.pending) out += std::string(", ") + tr("waits for the testers' data");
    else if (rule.pending_for(kind)) out += std::string(", ") + tr("may yet change for this kind");
    return out;
}

// A threshold's box: empty when unset (NaN), `unset` shown in it then.
bool threshold_input(const char* id, double& value, const char* unset) {
    char text[32] = {};
    if (!std::isnan(value)) std::snprintf(text, sizeof text, "%g", value);
    if (!ImGui::InputTextWithHint(id, unset, text, sizeof text, ImGuiInputTextFlags_CharsDecimal)) return false;
    std::string typed(text);
    for (auto& c : typed)
        if (c == ',') c = '.';
    char* end = nullptr;
    const double number = std::strtod(typed.c_str(), &end);
    if (typed.find_first_not_of(' ') == std::string::npos) value = std::numeric_limits<double>::quiet_NaN();
    else if (end != typed.c_str()) value = number;
    else return false;
    return true;
}

// Right-aligned in a table's cell.
void cell_text(const std::string& text, const bool number) {
    if (number) {
        const float width = ImGui::CalcTextSize(text.c_str()).x;
        const float room = ImGui::GetContentRegionAvail().x;
        if (width < room) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - width);
    }
    ImGui::TextUnformatted(text.c_str());
}

const std::vector<simulation::TapeRecord> no_records;

} // namespace

// --- The tape, its figures ---------------------------------------------------

void TapeViewer::open(const fs::path& file) {
    fs::path path = file;
    if (const auto tape = tape_of_journal(file)) path = *tape;
    select(path, written_lately(path));
}

void TapeViewer::set_by_time(const bool on) noexcept {
    axis_ = on ? Axis::time : Axis::path;
    fit_ = !follow_;
}

void TapeViewer::set_kind(const TrainKind kind) {
    if (kind == TrainKind::unknown) kind_chosen_.reset();
    else kind_chosen_ = kind;
    reanalyse();
}

std::string TapeViewer::kind_text() const {
    std::string out = train_kind_title(kind_);
    if (kind_chosen_) out += tr(" (chosen)");
    else if (journal_kind_by_ == "состав") out += tr(" (by the makeup)");
    else if (journal_kind_by_ == "номер") out += tr(" (by the number)");
    else if (journal_kind_by_ == "вагоны") out += tr(" (by the cars)");
    if (train_number_) out += trf(", train %u", static_cast<unsigned>(train_number_));
    return out;
}

void TapeViewer::select_line(const std::size_t line) {
    selected_ = line;
    center_on_ = line;
    scroll_table_ = true;
    follow_ = false;
}

std::string TapeViewer::hidden_columns() const {
    std::string out;
    const auto columns = table_columns();
    for (std::size_t c = 0; c < columns.size() && c < shown_.size(); ++c) {
        if (shown_[c]) continue;
        if (!out.empty()) out += ',';
        out += columns[c].id;
    }
    return out;
}

void TapeViewer::set_hidden_columns(const std::string& ids) {
    const auto columns = table_columns();
    shown_.assign(columns.size(), true);
    for (std::size_t c = 0; c < columns.size(); ++c) {
        const std::string_view id = columns[c].id;
        bool hidden = false;
        for (std::size_t from = 0; from <= ids.size();) {
            auto at = ids.find(',', from);
            if (at == std::string::npos) at = ids.size();
            if (std::string_view(ids).substr(from, at - from) == id) hidden = true;
            from = at + 1;
        }
        shown_[c] = !hidden;
    }
    shown_dirty_ = true;
}

void TapeViewer::load(const fs::path& rules_file) {
    load_rules_file(rules_file);
    refresh();
}

const std::vector<simulation::TapeRecord>& TapeViewer::records() const { return reader_ ? reader_->records() : no_records; }

void TapeViewer::scan(const ViewHost& host) {
    scanned_ = true;
    scanned_at_ = ImGui::GetTime();
    entries_ = list_tapes(host.own_folder, host.rts_root);
}

void TapeViewer::select(const fs::path& path, const bool rolling) {
    table_.reset();
    reader_.emplace(path);
    journal_.emplace(journal_path(path));
    summarized_ = journal_summarized_ = SIZE_MAX;
    hovered_ = selected_ = finding_ = center_on_ = SIZE_MAX;
    kind_chosen_.reset(); // chosen per tape
    refreshed_at_ = -1e9;
    grew_at_ = -1e9;
    export_status_.clear();
    refresh();
    // The tape rolling from its end; another one whole.
    follow_ = rolling;
    fit_ = !follow_;
    offset_ = 0.0;
}

void TapeViewer::refresh() {
    if (!reader_) return;
    const std::size_t before = reader_->records().size();
    reader_->refresh();
    if (journal_) journal_->refresh();
    if (reader_->records().size() > before && before > 0 && ImGui::GetCurrentContext()) grew_at_ = ImGui::GetTime();
    recompute();
}

void TapeViewer::recompute() {
    if (!reader_) return;
    const auto& records = reader_->records();
    const std::size_t rows = journal_ ? journal_->rows().size() : 0;
    if (records.size() == summarized_ && rows == journal_summarized_) return;
    table_.reset();
    distances_ = simulation::tape_distances(records);
    summary_ = simulation::summarize_tape(records);
    profile_ = tape_profile(records);
    static const std::vector<JournalRow> no_rows;
    const auto& journal = journal_ ? journal_->rows() : no_rows;
    events_ = journal_events(journal, records.size());
    journal_by_line_ = journal_rows_by_line(journal, records.size());
    const auto [number, kind] = journal_train(journal);
    train_number_ = number;
    journal_kind_ = kind;
    journal_kind_by_.clear();
    for (auto it = journal.rbegin(); it != journal.rend(); ++it)
        if (it->kind != TrainKind::unknown) {
            journal_kind_by_ = it->kind_by;
            break;
        }
    summarized_ = records.size();
    journal_summarized_ = rows;
    reanalyse();
}

void TapeViewer::load_rules_file(const fs::path& file) {
    rules_path_ = file;
    rules_loaded_ = true;
    RulesLoad load;
    if (file.empty()) {
        load.rules = default_rules();
    } else {
        load = load_rules(file);
    }
    rules_ = std::move(load.rules);
    rules_errors_ = std::move(load.errors);
    rules_file_found_ = load.file_found;
    reanalyse();
}

void TapeViewer::reanalyse() {
    table_.reset();
    if (!reader_) {
        findings_.clear();
        return;
    }
    const auto& records = reader_->records();
    const bool journal = journal_ && !journal_->rows().empty();
    kind_ = kind_chosen_ ? *kind_chosen_ : journal_kind_;
    TapeData data{records, distances_, journal ? &journal_->rows() : nullptr, journal ? &events_ : nullptr};
    data.kind = kind_;
    data.rows_by_line = journal ? &journal_by_line_ : nullptr;
    data.profile = &profile_;
    findings_ = analyse(data, rules_);
    table_.emplace(TableData{records, distances_, profile_, journal ? &journal_->rows() : nullptr, &journal_by_line_, &events_, &findings_, {}, {}});
    index_table(*table_);
    if (finding_ >= findings_.size()) finding_ = SIZE_MAX;
}

double TapeViewer::axis_at(const std::size_t line) const {
    if (axis_ == Axis::time) return static_cast<double>(line);
    return line < distances_.size() ? distances_[line] : 0.0;
}

double TapeViewer::axis_end() const {
    if (!reader_ || reader_->records().empty()) return 0.0;
    return axis_at(reader_->records().size() - 1);
}

std::size_t TapeViewer::line_at(const double axis) const {
    const std::size_t count = reader_ ? reader_->records().size() : 0;
    if (count == 0) return SIZE_MAX;
    if (axis_ == Axis::time) {
        const double line = std::round(axis);
        return line <= 0.0 ? 0 : (std::min)(static_cast<std::size_t>(line), count - 1);
    }
    const auto it = std::lower_bound(distances_.begin(), distances_.end(), axis);
    if (it == distances_.end()) return count - 1;
    auto line = static_cast<std::size_t>(it - distances_.begin());
    if (line > 0 && axis - distances_[line - 1] < distances_[line] - axis) --line;
    return line;
}

std::string TapeViewer::report(const fs::path& rolling) const {
    if (!reader_) return "no tape";
    char text[512];
    std::snprintf(text, sizeof text, "%s: %zu lines (%zu not read), path %.1f m, top %.1f km/h, stops %zu, overspeeds %zu%s",
                  utf8(reader_->path().filename()).c_str(), reader_->records().size(), reader_->skipped(), summary_.distance,
                  summary_.top_speed * 3.6, summary_.stops.size(), summary_.overspeeds.size(),
                  !rolling.empty() && reader_->path() == rolling ? ", rolling" : "");
    return text;
}

std::string TapeViewer::value_text(const Finding& f) const {
    const std::string_view check = f.rule < rules_.size() ? std::string_view(rules_[f.rule].check) : std::string_view();
    if (check == "overspeed" || check == "set_overspeed" || check == "klub_curve") return trf("+%.1f km/h", f.value);
    if (check == "brake_steps" || check == "brake_efficiency" || check == "ep_check") return trf("%.2f kgf/cm2", f.value);
    if (check == "brake_efficiency_due") return trf("%.1f km", f.value);
    if (check == "brake_efficiency_profile") return trf("%+.1f per mille", f.value);
    if (check == "brake_release") return f.value >= 0.0 ? trf("+%.2f kgf/cm2", f.value) : std::string();
    if (check == "stop" || check == "epk_off" || check == "no_map" || check == "wheel_slip" || check == "wheel_slide" ||
        check == "standing_unbraked" || check == "moving_unbraked" || check == "brake_test")
        return duration_text(static_cast<std::size_t>(f.value));
    return trf("%.0f km/h", f.value);
}

std::string TapeViewer::findings_text() const {
    std::string out;
    const auto& records = this->records();
    for (std::size_t k = 0; k < findings_.size(); ++k) {
        const auto& f = findings_[k];
        if (f.line >= records.size()) continue;
        const auto& rule = rules_[f.rule];
        out += trf("%zu. %s, %s: %s [%s, %s]: %s", k + 1, clock_text(records[f.line].game_time).c_str(),
                   place_text(records[f.line], f.line < distances_.size() ? distances_[f.line] : 0.0).c_str(), tr(rule.title.c_str()),
                   whose_text(rule, kind_).c_str(), value_text(f).c_str(), f.text.c_str());
        out += '\n';
    }
    return out;
}

bool TapeViewer::export_table(const fs::path& file, std::string& error) const {
    if (!table_) {
        error = tr("no tape");
        return false;
    }
    return export_csv(file, *table_, shown_, error);
}

// --- Drawing -----------------------------------------------------------------

void TapeViewer::draw(const ViewHost& host) {
    const double now = ImGui::GetTime();
    // A new tape is followed when the view showed the one rolling (or none).
    if (host.rolling != rolling_) {
        const bool on_rolling = !reader_ || (!rolling_.empty() && reader_->path() == rolling_);
        rolling_ = host.rolling;
        scanned_ = false;
        if (!host.rolling.empty() && on_rolling) select(host.rolling, true);
    }
    if (host.rts_root != rts_root_) {
        rts_root_ = host.rts_root;
        scanned_ = false;
    }
    if (!rules_loaded_ || host.rules_file != rules_path_) load_rules_file(host.rules_file);
    if (!scanned_ || (host.standalone && now - scanned_at_ > 5.0)) scan(host);
    if (shown_.size() != table_columns().size()) {
        shown_.clear();
        for (const auto& c : table_columns()) shown_.push_back(c.shown);
        shown_dirty_ = true;
    }
    if (!reader_) {
        if (!host.rolling.empty()) {
            select(host.rolling, true);
        } else if (!entries_.empty()) {
            select(entries_.front().path, host.standalone && written_lately(entries_.front().path));
        }
    }
    if (reader_ && now - refreshed_at_ >= 0.5) {
        refreshed_at_ = now;
        refresh();
    }

    draw_bar(host);
    if (!reader_) {
        ui::wrapped_text(host.no_tapes_hint.c_str());
        return;
    }
    if (!reader_->readable()) {
        ui::wrapped_text(trf("The file cannot be read: %s", utf8(reader_->path()).c_str()).c_str());
        return;
    }

    // What its reading starts with.
    std::string summary = trf("path %.2f km, time %s, top speed %.0f km/h, stops: %zu", summary_.distance / 1000.0,
                              duration_text(summary_.seconds).c_str(), summary_.top_speed * 3.6, summary_.stops.size());
    summary += ", ";
    summary += summary_.overspeeds.empty()
                   ? std::string(tr("above the limit: none"))
                   : trf("above the limit: %zu times, by %.1f km/h at most", summary_.overspeeds.size(), summary_.worst_overspeed * 3.6);
    if (reader_->skipped() > 0) summary += ", " + trf("lines not read: %zu", reader_->skipped());
    std::size_t violations = 0;
    for (const auto& f : findings_)
        if (is_violation(f, rules_)) ++violations;
    summary += ", " + trf("findings: %zu", violations);
    std::size_t remarks = 0;
    for (const auto& f : findings_)
        if (severity_of(f, rules_) == Severity::warning) ++remarks;
    if (remarks > 0) summary += ", " + trf("remarks: %zu", remarks);
    summary += ", ";
    summary += has_journal() ? trf("brake journal: %zu events", events_.size()) : std::string(tr("no brake journal"));
    summary += ", " + trf("kind of traffic: %s", kind_text().c_str());
    ui::wrapped_text(summary.c_str());

    // The inks, named (a row lower when the window is narrow).
    bool first = true;
    const auto legend = [&](const ImVec4& colour, const char* name) {
        if (!first) ui::same_line_for(name);
        first = false;
        ImGui::TextColored(colour, "%s", name);
    };
    legend(ImVec4(0.22f, 0.14f, 0.51f, 1.0f), tr("speed"));
    legend(ImVec4(0.80f, 0.14f, 0.14f, 1.0f), tr("limit"));
    legend(ImVec4(0.95f, 0.0f, 0.0f, 1.0f), tr("above the limit"));
    legend(ImVec4(0.10f, 0.33f, 0.69f, 1.0f), tr("brake pipe"));
    legend(ImVec4(0.67f, 0.29f, 0.08f, 1.0f), tr("brake cylinder"));
    legend(ImVec4(0.89f, 0.55f, 0.15f, 1.0f), tr("independent brake cylinder (also a DLL's ЭПТ)"));
    legend(ImVec4(0.45f, 0.45f, 0.45f, 1.0f), tr("equalising reservoir"));
    if (has_journal()) legend(ImVec4(0.24f, 0.35f, 0.59f, 1.0f), tr("journal events"));
    ui::wrapped_hint(tr("wheel: scale; drag: scroll; click: choose the line; double click: the whole tape; below: the line under the cursor (else the chosen one, else the last)"));

    const float line_height = ImGui::GetTextLineHeightWithSpacing();
    const float values_height = line_height * 4.0f + ImGui::GetStyle().ItemSpacing.y;
    const float room = ImGui::GetContentRegionAvail().y - values_height;
    const float paper_height = panels_ ? (std::max)(260.0f, room * 0.56f) : (std::max)(260.0f, room);
    draw_paper(paper_height);
    const auto& records = reader_->records();
    if (!records.empty()) {
        const std::size_t line = hovered_ < records.size() ? hovered_ : selected_ < records.size() ? selected_ : records.size() - 1;
        draw_values(line);
    }
    if (panels_) draw_panels(host);
}

void TapeViewer::draw_bar(const ViewHost& host) {
    const auto entry_text = [&](const TapeEntry& e) {
        std::string text = e.label;
        if (e.rts) text += " (RTS)";
        if (e.journal) text += tr(" (journal)");
        if (!rolling_.empty() && e.path == rolling_) text += tr(" (rolling)");
        return text;
    };
    std::string preview = tr("(none)");
    if (reader_) {
        preview = tape_label(utf8(reader_->path().filename()));
        for (const auto& e : entries_)
            if (e.path == reader_->path()) preview = entry_text(e);
        if ((rolling_.empty() || reader_->path() != rolling_) && ImGui::GetTime() - grew_at_ < 5.0) preview += tr(" (rolling)");
    }
    ImGui::SetNextItemWidth((std::min)(ImGui::GetFontSize() * 30.0f, ImGui::GetContentRegionAvail().x * 0.6f));
    if (ImGui::BeginCombo(tr("Tape"), preview.c_str(), ImGuiComboFlags_HeightLarge)) {
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const bool chosen = reader_ && reader_->path() == entries_[i].path;
            if (ImGui::Selectable(entry_text(entries_[i]).c_str(), chosen))
                select(entries_[i].path, (!rolling_.empty() && entries_[i].path == rolling_) || (host.standalone && written_lately(entries_[i].path)));
            ImGui::PopID();
        }
        if (entries_.empty()) ImGui::TextDisabled("%s", tr("(none)"));
        ImGui::EndCombo();
    }
    if (host.choose_open) {
        ui::same_line_for(tr("Open a file..."));
        if (ImGui::Button(tr("Open a file..."))) {
            if (const auto file = host.choose_open()) open(*file);
        }
    }
    ui::same_line_for(tr("Refresh the list"));
    if (ImGui::Button(tr("Refresh the list"))) scan(host);
    ui::same_line_for(tr("by the path"));
    if (ImGui::RadioButton(tr("by the path"), axis_ == Axis::path) && axis_ != Axis::path) {
        axis_ = Axis::path;
        fit_ = !follow_;
        if (selected_ != SIZE_MAX) center_on_ = selected_;
    }
    ui::same_line_for(tr("by the time"));
    if (ImGui::RadioButton(tr("by the time"), axis_ == Axis::time) && axis_ != Axis::time) {
        axis_ = Axis::time;
        fit_ = !follow_;
        if (selected_ != SIZE_MAX) center_on_ = selected_;
    }
    ui::same_line_for(tr("follow the end"));
    ImGui::Checkbox(tr("follow the end"), &follow_);
    ui::same_line_for(tr("Whole tape"));
    if (ImGui::Button(tr("Whole tape"))) {
        fit_ = true;
        follow_ = false;
    }
    ui::same_line_for(tr("Analysis, table, rules"));
    ImGui::Checkbox(tr("Analysis, table, rules"), &panels_);
    if (reader_) draw_kind();
}

// The kind of traffic the rules take the tape for: the brake journal's, or
// one chosen (a tape without it: an old one, RTS's).
void TapeViewer::draw_kind() {
    const float width = ImGui::GetFontSize() * 15.0f;
    ui::same_line_if_fits(width + ImGui::CalcTextSize(tr("kind of traffic")).x + ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(width);
    const std::string preview = kind_chosen_ ? std::string(train_kind_title(*kind_chosen_))
                                             : trf("by the journal: %s", train_kind_title(journal_kind_));
    if (!ImGui::BeginCombo(tr("kind of traffic"), preview.c_str())) return;
    if (ImGui::Selectable(trf("by the journal: %s", train_kind_title(journal_kind_)).c_str(), !kind_chosen_)) set_kind(TrainKind::unknown);
    for (const auto kind : train_kinds) {
        ImGui::PushID(static_cast<int>(kind));
        if (ImGui::Selectable(train_kind_title(kind), kind_chosen_ && *kind_chosen_ == kind)) set_kind(kind);
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

void TapeViewer::draw_paper(const float height) {
    const auto& records = reader_->records();
    ImVec2 size(ImGui::GetContentRegionAvail().x, height);
    size.x = (std::max)(size.x, 200.0f);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##tape_paper", size, ImGuiButtonFlags_MouseButtonLeft);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    if (ImGui::IsItemActivated()) dragged_ = false;
    const bool released = ImGui::IsItemDeactivated();
    auto& io = ImGui::GetIO();

    const float font = ImGui::GetFontSize();
    const float margin = font * 3.6f;
    const float left = corner.x + margin;
    const float right = corner.x + size.x - 6.0f;
    const float width = (std::max)(right - left, 50.0f);

    // Where it is: the follow, the fit, a line to centre, the wheel and the drag.
    const double end = axis_end();
    double& px = scale();
    const double least = axis_ == Axis::path ? 1e-4 : 1e-3;
    const double most = axis_ == Axis::path ? 50.0 : 60.0;
    if (fit_ && !records.empty()) {
        fit_ = false;
        px = std::clamp(width * 0.98 / (std::max)(end, 1.0), least, most);
        offset_ = 0.0;
    }
    if (hovered && io.MouseWheel != 0.0f) {
        const double at = offset_ + (io.MousePos.x - left) / px;
        px = std::clamp(px * std::pow(1.25, static_cast<double>(io.MouseWheel)), least, most);
        offset_ = at - (io.MousePos.x - left) / px;
    }
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) && io.MouseDelta.x != 0.0f) {
        offset_ -= io.MouseDelta.x / px;
        follow_ = false;
        dragged_ = true;
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        fit_ = true;
        follow_ = false;
    }
    const double visible = width / px;
    if (center_on_ < records.size()) {
        // In the middle, unless that shows paper before the start or past the end.
        offset_ = std::clamp(axis_at(center_on_) - visible * 0.5, 0.0, (std::max)(end - visible, 0.0));
        follow_ = false;
        center_on_ = SIZE_MAX;
    }
    if (follow_) offset_ = (std::max)(0.0, end - visible * 0.92);
    offset_ = std::clamp(offset_, -visible * 0.5, (std::max)(end - visible * 0.1, 0.0));
    const auto x_of = [&](const std::size_t line) { return static_cast<float>(left + (axis_at(line) - offset_) * px); };

    // The lanes, top to bottom: the speed, the time pen, the cab signal, the
    // pressures (with the journal's events), the track's profile; the marks.
    const float top = corner.y + 4.0f;
    const float ruler = font * 2.0f + 10.0f;
    const float room = size.y - 8.0f - ruler - 18.0f;
    const float speed_top = top, speed_bottom = speed_top + room * 0.44f;
    const float time_top = speed_bottom + 6.0f, time_bottom = time_top + room * 0.10f;
    const float signal_top = time_bottom + 4.0f, signal_bottom = signal_top + (std::max)(room * 0.06f, font + 4.0f);
    const float profile_height = (std::max)(room * 0.13f, font * 2.6f);
    const float pressure_top = signal_bottom + 8.0f;
    const float pressure_bottom = (std::max)(pressure_top + 30.0f, corner.y + size.y - 4.0f - ruler - profile_height - 6.0f);
    const float profile_top = pressure_bottom + 6.0f, profile_bottom = profile_top + profile_height;
    const float ruler_top = profile_bottom + 2.0f;

    ImDrawList* list = ImGui::GetWindowDrawList();
    list->PushClipRect(corner, ImVec2(corner.x + size.x, corner.y + size.y), true);
    list->AddRectFilled(corner, ImVec2(corner.x + size.x, corner.y + size.y), paper);

    // The speed's scale: the 3СЛ-2М's 150 km/h, more when the tape went faster.
    const double top_kmh = summary_.top_speed * 3.6 > 145.0 ? 220.0 : 150.0;
    const auto speed_y = [&](const double kmh) {
        return static_cast<float>(speed_bottom - (speed_bottom - speed_top) * (std::clamp(kmh, 0.0, top_kmh) / top_kmh));
    };
    constexpr double top_atm = 7.0;
    const auto pressure_y = [&](const double atm) {
        return static_cast<float>(pressure_bottom - (pressure_bottom - pressure_top) * (std::clamp(atm, 0.0, top_atm) / top_atm));
    };
    const float label_x = corner.x + 3.0f;
    const auto scale_label = [&](const float y, const char* text) { list->AddText(ImVec2(label_x, y - font * 0.5f), print, text); };
    char text[64];
    for (int kmh = 0; kmh <= static_cast<int>(top_kmh); kmh += 10) {
        const float y = speed_y(kmh);
        list->AddLine(ImVec2(left, y), ImVec2(right, y), kmh % 50 == 0 ? grid_major : grid_minor);
        if (kmh % (top_kmh > 150.0 ? 40 : 20) == 0 && (speed_bottom - speed_top) > font * 4.0f) {
            std::snprintf(text, sizeof text, "%d", kmh);
            scale_label(y, text);
        }
    }
    for (int atm = 0; atm <= static_cast<int>(top_atm); ++atm) {
        const float y = pressure_y(atm);
        list->AddLine(ImVec2(left, y), ImVec2(right, y), atm % 5 == 0 ? grid_major : grid_minor);
        if ((pressure_bottom - pressure_top) > font * (atm % 2 == 0 ? 3.5f : 7.0f)) {
            std::snprintf(text, sizeof text, "%d", atm);
            scale_label(y, text);
        }
    }
    list->AddRect(ImVec2(left, time_top), ImVec2(right, time_bottom), grid_major);
    list->AddRect(ImVec2(left, signal_top), ImVec2(right, signal_bottom), grid_major);
    list->AddRect(ImVec2(left, profile_top), ImVec2(right, profile_bottom), grid_major);
    list->AddText(ImVec2(left + 4.0f, speed_top + 1.0f), print, tr("km/h"));
    list->AddText(ImVec2(label_x, time_top + 1.0f), print, tr("time"));
    list->AddText(ImVec2(label_x, signal_top + (signal_bottom - signal_top - font) * 0.5f), print, tr("cab signal"));
    list->AddText(ImVec2(left + 4.0f, pressure_top + 1.0f), print, tr("kgf/cm2"));
    list->AddText(ImVec2(label_x, profile_top + 1.0f), print, tr("profile"));
    list->AddText(ImVec2(label_x, profile_top + font + 2.0f), print, tr("per mille"));

    if (records.empty()) {
        list->AddText(ImVec2(left + 8.0f, speed_top + (speed_bottom - speed_top) * 0.5f), print, tr("no lines yet"));
        list->PopClipRect();
        hovered_ = SIZE_MAX;
        return;
    }

    // The lines in view, one more each side.
    const std::size_t count = records.size();
    std::size_t first = line_at(offset_);
    std::size_t last = line_at(offset_ + visible);
    first = first > 0 ? first - 1 : 0;
    last = (std::min)(last + 1, count - 1);
    if (axis_ == Axis::path) {
        // A standing at either edge: all of it.
        while (first > 0 && distances_[first - 1] >= offset_ - 1.0 / px) --first;
        while (last + 1 < count && distances_[last + 1] <= offset_ + visible + 1.0 / px) ++last;
    }

    // The finding chosen: its stretch shaded across the lanes.
    if (finding_ < findings_.size()) {
        const auto& f = findings_[finding_];
        if (f.line <= last && f.last >= first) {
            const float x0 = x_of(f.line), x1 = (std::max)(x_of(f.last), x0 + 3.0f);
            list->AddRectFilled(ImVec2(x0, speed_top), ImVec2(x1, profile_bottom), chosen_span);
        }
    }

    // The marks under the paper: the path (from the tape's start) or the
    // game clock, a line across the lanes each; the kilometre posts.
    const float mark_y = ruler_top + 2.0f;
    const float post_y = mark_y + font + 3.0f;
    if (axis_ == Axis::path) {
        const double step = mark_step(px, font * 6.0, {10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000, 500000});
        for (double at = std::ceil(offset_ / step) * step; at <= offset_ + visible; at += step) {
            if (at < 0.0) continue;
            const float x = static_cast<float>(left + (at - offset_) * px);
            list->AddLine(ImVec2(x, speed_top), ImVec2(x, pressure_bottom + 3.0f), grid_minor);
            if (step < 1000.0) {
                std::snprintf(text, sizeof text, tr("%.0f m"), at);
            } else if (std::fmod(step, 1000.0) == 0.0) {
                std::snprintf(text, sizeof text, tr("%.0f km"), at / 1000.0);
            } else {
                std::snprintf(text, sizeof text, tr("%.1f km"), at / 1000.0);
            }
            list->AddText(ImVec2(x + 2.0f, mark_y), print, text);
        }
    } else {
        const double step = mark_step(px, font * 6.0, {10, 30, 60, 120, 300, 600, 1200, 1800, 3600, 7200, 14400, 28800});
        const auto every = static_cast<std::int32_t>(step);
        float free_from = -1e9f; // the game's clock may jump (set by hand): marks too close lose their label
        for (std::size_t i = first; i <= last; ++i) {
            const std::int32_t t = records[i].game_time;
            if (((t % every) + every) % every != 0) continue;
            if (i > 0 && records[i - 1].game_time == t) continue;
            const float x = x_of(i);
            list->AddLine(ImVec2(x, speed_top), ImVec2(x, pressure_bottom + 3.0f), grid_minor);
            if (x < free_from) continue;
            const std::string label = clock_text(t, step < 60.0);
            list->AddText(ImVec2(x + 2.0f, mark_y), print, label.c_str());
            free_from = x + ImGui::CalcTextSize(label.c_str()).x + 8.0f;
        }
    }
    {
        float free_from = -1e9f;
        for (std::size_t i = (std::max)(first, std::size_t{1}); i <= last; ++i) {
            const float a = records[i - 1].ordinate, b = records[i].ordinate;
            if (a < 0.0f || b < 0.0f || std::floor(a) == std::floor(b)) continue;
            const float x = x_of(i);
            if (x < free_from) continue; // under the last one's label: neither its stroke nor its label
            list->AddLine(ImVec2(x, post_y), ImVec2(x, post_y + font), print, 1.5f);
            std::snprintf(text, sizeof text, tr("%d km"), static_cast<int>(std::floor((std::max)(a, b))));
            list->AddText(ImVec2(x + 3.0f, post_y), print, text);
            free_from = x + ImGui::CalcTextSize(text).x + 8.0f;
        }
    }

    // The cab signal: a ribbon in its lamps' colours, named where it changes.
    {
        float free_from = -1e9f;
        const float mid = (signal_top + signal_bottom) * 0.5f;
        for (std::size_t i = first; i <= last;) {
            std::size_t j = i;
            while (j + 1 <= last && records[j + 1].signal == records[i].signal) ++j;
            const float x0 = x_of(i);
            const float x1 = j + 1 < count ? x_of(j + 1) : x_of(j) + static_cast<float>((axis_ == Axis::path ? std::abs(records[j].velocity) : 1.0) * px);
            const auto colours = lamp(records[i].signal);
            const float x1v = (std::max)(x1, x0 + 1.0f);
            list->AddRectFilled(ImVec2(x0, signal_top + 1.0f), ImVec2(x1v, mid), colours.top);
            list->AddRectFilled(ImVec2(x0, mid), ImVec2(x1v, signal_bottom - 1.0f), colours.bottom);
            if (records[i].signal == 4) list->AddLine(ImVec2(x0, mid), ImVec2(x1v, mid), print);
            const char* name = aspect_name(records[i].signal);
            const float w = ImGui::CalcTextSize(name).x;
            if (x1v - x0 >= w + 6.0f && (std::max)(x0, left) >= free_from) {
                const float at = (std::max)(x0, left) + 3.0f;
                list->AddText(ImVec2(at, signal_top + (signal_bottom - signal_top - font) * 0.5f), print, name);
                free_from = at + w + 4.0f;
            }
            i = j + 1;
        }
    }

    // The time pen: across its lane in ten minutes of the game's clock,
    // then back (by the path a standing draws it up and down in place).
    {
        Pen pen(list, ink_time, 1.2f);
        float free_from = -1e9f;
        for (std::size_t i = first; i <= last; ++i) {
            const std::int32_t t = ((records[i].game_time % 86400) + 86400) % 86400;
            const float x = x_of(i);
            pen.to(x, time_bottom - 2.0f - (time_bottom - time_top - 4.0f) * static_cast<float>(t % 600) / 600.0f);
            if (i > first && t / 600 != (((records[i - 1].game_time % 86400) + 86400) % 86400) / 600 && x >= free_from) {
                const std::string clock = clock_text(t / 600 * 600, false);
                list->AddText(ImVec2(x + 2.0f, time_bottom - font - 1.0f), print, clock.c_str());
                free_from = x + ImGui::CalcTextSize(clock.c_str()).x + 6.0f;
            }
        }
    }

    // The brake journal's events: a stroke across the pressures each, named
    // where there is room (the emergency's red).
    if (!events_.empty()) {
        float last_x = -1e9f;
        float free_from[2] = {-1e9f, -1e9f};
        const auto from = std::lower_bound(events_.begin(), events_.end(), first, [](const JournalEvent& e, const std::size_t line) { return e.line < line; });
        for (auto it = from; it != events_.end() && it->line <= last; ++it) {
            if (it->kind == EventKind::start) continue;
            const float x = x_of(it->line);
            const ImU32 ink = event_ink(it->kind);
            if (x - last_x >= 1.0f || is_emergency(it->kind)) {
                list->AddLine(ImVec2(x, pressure_top), ImVec2(x, pressure_bottom), (ink & 0x00FFFFFFu) | 0x90000000u, is_emergency(it->kind) ? 2.0f : 1.0f);
                last_x = x;
            }
            const std::string label = short_event(it->text);
            const float w = ImGui::CalcTextSize(label.c_str()).x;
            for (int row = 0; row < 2; ++row) {
                if (x + 2.0f < free_from[row]) continue;
                const float y = pressure_top + 2.0f + static_cast<float>(row) * (font + 1.0f) + font + 2.0f;
                if (y + font > pressure_bottom) break;
                list->AddText(ImVec2(x + 2.0f, y), ink, label.c_str());
                free_from[row] = x + w + 8.0f;
                break;
            }
        }
    }

    // The pressures: the equalising reservoir (RTS 0.44.1's tapes have
    // none: not drawn then), the independent brake's cylinder (field 7:
    // the engine's own brake, and on MaDaDev's multiple units their ЭПТ,
    // Brakes.dll filling it in every car; drawn where it was used), the
    // cylinder, the brake pipe.
    bool any_equalising = false;
    for (std::size_t i = first; i <= last && !any_equalising; ++i) any_equalising = records[i].equalising > 0.0f;
    if (any_equalising) {
        Pen pen(list, ink_equalising, 1.0f);
        for (std::size_t i = first; i <= last; ++i) pen.to(x_of(i), pressure_y(records[i].equalising));
    }
    bool any_independent = false;
    for (std::size_t i = first; i <= last && !any_independent; ++i) any_independent = records[i].independent > 0.02f;
    if (any_independent) {
        Pen pen(list, ink_independent, 1.5f);
        for (std::size_t i = first; i <= last; ++i) pen.to(x_of(i), pressure_y(records[i].independent));
    }
    {
        Pen pen(list, ink_cylinder, 1.5f);
        for (std::size_t i = first; i <= last; ++i) pen.to(x_of(i), pressure_y(records[i].cylinder));
    }
    {
        Pen pen(list, ink_pipe, 1.5f);
        for (std::size_t i = first; i <= last; ++i) pen.to(x_of(i), pressure_y(records[i].train_pipe));
    }

    // The track's profile: the grades as stretches (up, down, level) with
    // their per mille, the height as a line over them.
    if (profile_.status != TapeProfile::Status::ok) {
        const char* why = profile_.status == TapeProfile::Status::no_coordinates
                              ? tr("no profile: the tape's lines have no position (all at 0)")
                          : profile_.status == TapeProfile::Status::not_moved ? tr("no profile: the train did not move")
                                                                              : tr("no profile");
        list->AddText(ImVec2(left + 8.0f, profile_top + (profile_height - font) * 0.5f), print, why);
    } else {
        const float band_top = profile_top + profile_height * 0.55f;
        float free_from = -1e9f;
        float low = 1e9f, high = -1e9f;
        for (std::size_t i = first; i <= last; ++i) {
            low = (std::min)(low, profile_.height[i]);
            high = (std::max)(high, profile_.height[i]);
        }
        const auto from = std::lower_bound(profile_.elements.begin(), profile_.elements.end(), first,
                                           [](const ProfileElement& e, const std::size_t line) { return e.last < line; });
        for (auto it = from; it != profile_.elements.end() && it->first <= last; ++it) {
            const float x0 = (std::max)(x_of(it->first), left);
            const float x1 = (std::min)(x_of(it->last), right);
            if (x1 <= x0) continue;
            const ImU32 fill = it->grade > 0.5 ? ink_rise : it->grade < -0.5 ? ink_fall : ink_level;
            list->AddRectFilled(ImVec2(x0, band_top), ImVec2(x1, profile_bottom - 1.0f), fill);
            list->AddLine(ImVec2(x0, band_top), ImVec2(x0, profile_bottom - 1.0f), print);
            std::snprintf(text, sizeof text, "%+.1f", std::abs(it->grade) < 0.05 ? 0.0 : it->grade);
            const float w = ImGui::CalcTextSize(text).x;
            if (x1 - x0 >= w + 4.0f && x0 >= free_from) {
                list->AddText(ImVec2(x0 + (x1 - x0 - w) * 0.5f, band_top + (profile_bottom - band_top - font) * 0.5f), print, text);
                free_from = x0 + (x1 - x0 + w) * 0.5f + 4.0f;
            }
        }
        // The height over the lane's upper part, scaled to what is in view
        // (2 m at least), its least and most named.
        const float h_top = profile_top + 3.0f, h_bottom = band_top - 3.0f;
        const float spread = (std::max)(high - low, 2.0f);
        const float mid_h = (low + high) * 0.5f;
        Pen pen(list, ink_height, 1.4f);
        for (std::size_t i = first; i <= last; ++i) {
            const float t = (profile_.height[i] - (mid_h - spread * 0.5f)) / spread;
            pen.to(x_of(i), h_bottom - (h_bottom - h_top) * t);
        }
        pen.finish();
        std::snprintf(text, sizeof text, tr("%.0f..%.0f m"), static_cast<double>(low), static_cast<double>(high));
        list->AddText(ImVec2(right - ImGui::CalcTextSize(text).x - 4.0f, profile_top + 1.0f), print, text);
    }

    // The limit in force (in steps; off the scale, as with no limit, not
    // drawn), the speed, and in red where it went above the limit.
    {
        Pen pen(list, ink_limit, 1.3f);
        const auto limit_y = [&](const std::size_t i) {
            const double kmh = records[i].speed_limit * 3.6;
            return kmh > top_kmh ? std::nanf("") : speed_y(kmh);
        };
        for (std::size_t i = first; i <= last; ++i) {
            const float x = x_of(i);
            if (i > first && records[i].speed_limit != records[i - 1].speed_limit) pen.to(x, limit_y(i - 1));
            pen.to(x, limit_y(i));
        }
    }
    {
        Pen pen(list, ink_speed, 1.6f);
        for (std::size_t i = first; i <= last; ++i) pen.to(x_of(i), speed_y(std::abs(records[i].velocity) * 3.6));
    }
    for (const auto& run : summary_.overspeeds) {
        if (run.first > last || run.first + run.lines <= first) continue;
        Pen pen(list, ink_over, 2.6f);
        const std::size_t to = (std::min)(run.first + run.lines - 1, last);
        for (std::size_t i = (std::max)(run.first, first); i <= to; ++i) pen.to(x_of(i), speed_y(std::abs(records[i].velocity) * 3.6));
    }
    // The stops, with how long.
    {
        float free_from = -1e9f;
        for (const auto& run : summary_.stops) {
            if (run.first > last || run.first + run.lines <= first) continue;
            const float x = axis_ == Axis::path ? x_of(run.first) : (x_of(run.first) + x_of(run.first + run.lines - 1)) * 0.5f;
            list->AddLine(ImVec2(x, speed_bottom - font * 1.6f), ImVec2(x, speed_bottom), print, 1.5f);
            if (x < free_from) continue;
            const std::string label = trf("standing %s", duration_text(run.lines).c_str());
            list->AddText(ImVec2(x + 3.0f, speed_bottom - font * 1.4f), print, label.c_str());
            free_from = x + ImGui::CalcTextSize(label.c_str()).x + 8.0f;
        }
    }
    // The findings: their numbers on flags at the top of the speed's lane.
    {
        float free_from = -1e9f;
        for (std::size_t k = 0; k < findings_.size(); ++k) {
            const auto& f = findings_[k];
            if (f.line < first || f.line > last) continue;
            const auto weight = severity_of(f, rules_);
            const bool violation = weight == Severity::violation;
            const float x = x_of(f.line);
            const ImU32 ink = violation ? ink_over : weight == Severity::warning ? ink_remark : ink_note;
            list->AddLine(ImVec2(x, speed_top + font + 4.0f), ImVec2(x, speed_bottom), (ink & 0x00FFFFFFu) | 0x60000000u, 1.0f);
            if (x < free_from) continue;
            std::snprintf(text, sizeof text, "%zu", k + 1);
            const ImVec2 t = ImGui::CalcTextSize(text);
            const ImVec2 a(x, speed_top + 2.0f), b(x + t.x + 6.0f, speed_top + 4.0f + t.y);
            list->AddRectFilled(a, b, k == finding_ ? chosen_line : ink);
            list->AddText(ImVec2(a.x + 3.0f, a.y + 1.0f), IM_COL32(255, 255, 255, 255), text);
            free_from = b.x + 3.0f;
        }
    }

    // The line chosen, and the one under the cursor (a click chooses it).
    if (selected_ >= first && selected_ <= last) {
        const float x = x_of(selected_);
        list->AddLine(ImVec2(x, speed_top), ImVec2(x, profile_bottom), chosen_line, 1.5f);
    }
    hovered_ = SIZE_MAX;
    if (hovered && io.MousePos.x >= left && io.MousePos.x <= right) {
        hovered_ = line_at(offset_ + (io.MousePos.x - left) / px);
        if (hovered_ < count) {
            const float x = x_of(hovered_);
            list->AddLine(ImVec2(x, speed_top), ImVec2(x, profile_bottom), cursor_line, 1.0f);
        }
    }
    if (released && !dragged_ && hovered_ < count) {
        selected_ = hovered_;
        scroll_table_ = true;
        // The finding there, if any.
        finding_ = SIZE_MAX;
        if (table_ && selected_ < table_->findings_at.size() && !table_->findings_at[selected_].empty()) finding_ = table_->findings_at[selected_].front();
    }
    list->AddLine(ImVec2(left, speed_top), ImVec2(left, profile_bottom), grid_major);
    list->PopClipRect();
}

void TapeViewer::draw_values(const std::size_t line) const {
    const auto& records = reader_->records();
    const auto& r = records[line];
    const auto join = [](std::string& to, const std::string& part) {
        if (!to.empty()) to += ", ";
        to += part;
    };
    std::string first = trf("%s (computer %s)", clock_text(r.game_time).c_str(),
                            clock_text(r.clock_hour * 3600 + r.clock_minute * 60 + r.clock_second).c_str());
    join(first, trf("path %.3f km", (line < distances_.size() ? distances_[line] : 0.0) / 1000.0));
    if (r.ordinate >= 0.0f) join(first, trf("kilometre %.3f", static_cast<double>(r.ordinate)));
    join(first, trf("line %zu of %zu", line + 1, records.size()));
    if (line < profile_.grade.size() && std::isfinite(profile_.grade[line]))
        join(first, trf("grade %+.1f per mille, height %.2f m", std::abs(profile_.grade[line]) < 0.05f ? 0.0 : static_cast<double>(profile_.grade[line]), static_cast<double>(r.y)));

    std::string second = trf("speed %.1f km/h", std::abs(r.velocity) * 3.6);
    join(second, r.speed_limit >= 99.9f ? std::string(tr("no limit")) : trf("limit %.0f km/h", r.speed_limit * 3.6));
    join(second, trf("signal %s, %.0f m to it", aspect_name(r.signal), static_cast<double>(r.signal_distance)));
    join(second, trf("throttle %u", r.throttle));
    join(second, trf("sand %.2f", static_cast<double>(r.sanding)));
    join(second, tr((r.pantographs & 3u) == 3u ? "pantographs 1 and 2 up"
                    : (r.pantographs & 1u) != 0 ? "pantograph 1 up"
                    : (r.pantographs & 2u) != 0 ? "pantograph 2 up"
                                                : "pantographs down"));

    std::string third = trf("BP %.2f, BC %.2f, independent %.2f, ER %.2f kgf/cm2", static_cast<double>(r.train_pipe),
                            static_cast<double>(r.cylinder), static_cast<double>(r.independent), static_cast<double>(r.equalising));
    join(third, tr(r.ep ? "EP brake on" : "EP brake off"));
    join(third, trf("consumption %.2f", static_cast<double>(r.consumption)));
    join(third, trf("%.0f t, %u cars, %u locomotives, %.1f m", r.mass / 1000.0, r.cars, r.locomotives, r.length));

    // The journal's and the analysis' at this line.
    std::string fourth;
    if (line < journal_by_line_.size() && journal_ && journal_by_line_[line] < journal_->rows().size()) {
        const auto& valve = journal_->rows()[journal_by_line_[line]].valve;
        if (!valve.empty() && valve != "-") join(fourth, trf("driver's valve %s", valve.c_str()));
    }
    if (table_ && line < table_->events_at.size())
        for (const auto k : table_->events_at[line]) join(fourth, events_[k].text);
    if (table_ && line < table_->findings_at.size())
        for (const auto k : table_->findings_at[line]) join(fourth, trf("№%zu %s", k + 1, tr(rules_[findings_[k].rule].title.c_str())));

    ui::wrapped_text(first.c_str());
    ui::wrapped_text(second.c_str());
    ui::wrapped_text(third.c_str());
    if (!fourth.empty()) ui::wrapped_text(fourth.c_str());
}

void TapeViewer::draw_panels(const ViewHost& host) {
    ImGui::Separator();
    if (!ImGui::BeginTabBar("##tape_panels")) return;
    const auto tab = [&](const char* label, const Panel panel) {
        const ImGuiTabItemFlags flags = panel_asked_ && panel_ == panel ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        const bool open = ImGui::BeginTabItem(label, nullptr, flags);
        if (open && !panel_asked_) panel_ = panel;
        return open;
    };
    std::size_t violations = 0;
    for (const auto& f : findings_)
        if (is_violation(f, rules_)) ++violations;
    if (tab(trf("Analysis (%zu)###findings", violations).c_str(), Panel::findings)) {
        draw_findings();
        ImGui::EndTabItem();
    }
    if (tab(tr("Table###table"), Panel::table)) {
        draw_table(host);
        ImGui::EndTabItem();
    }
    if (tab(tr("Rules###rules"), Panel::rules)) {
        draw_rules();
        ImGui::EndTabItem();
    }
    panel_asked_ = false;
    ImGui::EndTabBar();
}

void TapeViewer::draw_findings() {
    const auto& records = reader_->records();
    // How many of each rule.
    std::string counts;
    for (std::size_t k = 0; k < rules_.size(); ++k) {
        if (!rules_[k].enabled) continue;
        std::size_t n = 0;
        for (const auto& f : findings_)
            if (f.rule == k) ++n;
        if (!counts.empty()) counts += "; ";
        counts += trf("%s: %zu", tr(rules_[k].title.c_str()), n);
        if (!rules_[k].applies_to(kind_)) counts += std::string(" ") + tr("(not for this kind)");
        else if (rules_[k].silent_for(kind_)) counts += std::string(" ") + tr("(no thresholds for this kind)");
    }
    ui::wrapped_text(counts.c_str());
    ui::wrapped_hint(tr("A click on a finding shows its place on the paper. \"openRTS's own\": openRTS's measure, not a decoding standard's; \"by the testers' data\": a rule as the testers who drive for real told it. The rules and their thresholds: the Rules tab."));
    if (findings_.empty()) {
        ui::wrapped_text(tr("Nothing found by the rules enabled."));
        return;
    }
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                      ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##tape_findings", 6, flags)) return;
    const float font = ImGui::GetFontSize();
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn(tr("No."), ImGuiTableColumnFlags_WidthFixed, font * 3.0f);
    ImGui::TableSetupColumn(tr("time"), ImGuiTableColumnFlags_WidthFixed, font * 5.0f);
    ImGui::TableSetupColumn(tr("where"), ImGuiTableColumnFlags_WidthFixed, font * 9.5f);
    ImGui::TableSetupColumn(tr("rule"), ImGuiTableColumnFlags_WidthFixed, font * 16.0f);
    ImGui::TableSetupColumn(tr("value"), ImGuiTableColumnFlags_WidthFixed, font * 6.0f);
    ImGui::TableSetupColumn(tr("what"), ImGuiTableColumnFlags_WidthFixed, font * 46.0f);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(findings_.size()));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const auto k = static_cast<std::size_t>(row);
            const auto& f = findings_[k];
            const auto& rule = rules_[f.rule];
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            const auto weight = severity_of(f, rules_);
            const bool violation = weight != Severity::note;
            if (violation)
                ImGui::PushStyleColor(ImGuiCol_Text, weight == Severity::violation ? ImVec4(1.0f, 0.45f, 0.40f, 1.0f) : ImVec4(0.95f, 0.65f, 0.2f, 1.0f));
            char label[32];
            std::snprintf(label, sizeof label, "%zu##finding", k + 1);
            if (ImGui::Selectable(label, finding_ == k, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                finding_ = k;
                select_line(f.line);
            }
            if (violation) ImGui::PopStyleColor();
            if (f.line >= records.size()) continue;
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(clock_text(records[f.line].game_time).c_str());
            ImGui::TableSetColumnIndex(2);
            ui::wrapped_text(place_text(records[f.line], f.line < distances_.size() ? distances_[f.line] : 0.0).c_str());
            ImGui::TableSetColumnIndex(3);
            ui::wrapped_text(tr(rule.title.c_str()));
            ui::wrapped_hint(whose_text(rule, kind_).c_str());
            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(value_text(f).c_str());
            ImGui::TableSetColumnIndex(5);
            ui::wrapped_text(f.text.c_str());
        }
    }
    ImGui::EndTable();
}

void TapeViewer::draw_table(const ViewHost& host) {
    if (!table_) return;
    const auto columns = table_columns();
    if (ImGui::Button(tr("Columns..."))) ImGui::OpenPopup("##tape_columns");
    if (ImGui::BeginPopup("##tape_columns")) {
        for (std::size_t c = 0; c < columns.size(); ++c) {
            bool on = shown_[c];
            if (ImGui::Checkbox(tr(columns[c].title), &on)) {
                shown_[c] = on;
                shown_dirty_ = true;
            }
        }
        ImGui::EndPopup();
    }
    ui::same_line_for(tr("Export to CSV..."));
    if (ImGui::Button(tr("Export to CSV..."))) {
        const fs::path suggested = default_export_path(reader_->path());
        std::optional<fs::path> file = suggested;
        if (host.choose_export) file = host.choose_export(suggested);
        if (file) {
            std::string error;
            export_failed_ = !export_csv(*file, *table_, shown_, error);
            export_status_ = export_failed_ ? error : trf("written: %s", utf8(*file).c_str());
        }
    }
    if (!export_status_.empty()) {
        if (export_failed_) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.40f, 1.0f));
        ui::wrapped_text(export_status_.c_str());
        if (export_failed_) ImGui::PopStyleColor();
    }
    ui::wrapped_hint(tr("A click on a row shows that line on the paper (and a click on the paper chooses its row). Columns: the button above or a right click on the headers; the CSV has the columns shown."));

    const auto& records = reader_->records();
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders |
                                      ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##tape_table", static_cast<int>(columns.size()), flags)) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    for (const auto& c : columns) ImGui::TableSetupColumn(tr(c.title), std::string_view(c.id) == "line" ? ImGuiTableColumnFlags_NoHide : 0);
    if (shown_dirty_) {
        for (std::size_t c = 0; c < columns.size(); ++c) ImGui::TableSetColumnEnabled(static_cast<int>(c), shown_[c] || c == 0);
        shown_dirty_ = false;
    }
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(records.size()));
    if (scroll_table_ && selected_ < records.size()) clipper.IncludeItemByIndex(static_cast<int>(selected_));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const auto line = static_cast<std::size_t>(row);
            ImGui::TableNextRow();
            if (line < table_->findings_at.size() && !table_->findings_at[line].empty()) {
                // A violation's lines in red, a remark's in amber, a note's (a standing) in grey.
                bool violation = false, remark = false;
                for (const auto k : table_->findings_at[line]) {
                    if (k >= findings_.size()) continue;
                    const auto weight = severity_of(findings_[k], rules_);
                    violation = violation || weight == Severity::violation;
                    remark = remark || weight == Severity::warning;
                }
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, violation ? IM_COL32(150, 40, 40, 90)
                                                                  : remark  ? IM_COL32(170, 110, 0, 80)
                                                                            : IM_COL32(110, 110, 120, 60));
            }
            for (std::size_t c = 0; c < columns.size(); ++c) {
                if (!ImGui::TableSetColumnIndex(static_cast<int>(c))) continue;
                const std::string cell = table_cell(*table_, c, line);
                if (c == 0) {
                    if (ImGui::Selectable((cell + "##row").c_str(), selected_ == line, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                        selected_ = line;
                        center_on_ = line;
                        follow_ = false;
                        finding_ = SIZE_MAX;
                        if (!table_->findings_at[line].empty()) finding_ = table_->findings_at[line].front();
                    }
                    if (scroll_table_ && line == selected_) {
                        ImGui::SetScrollHereY(0.4f);
                        scroll_table_ = false;
                    }
                } else {
                    cell_text(cell, columns[c].number);
                }
            }
        }
    }
    // The columns as the person left them (also by the headers' menu).
    for (std::size_t c = 0; c < columns.size(); ++c)
        shown_[c] = (ImGui::TableGetColumnFlags(static_cast<int>(c)) & ImGuiTableColumnFlags_IsEnabled) != 0;
    ImGui::EndTable();
}

void TapeViewer::draw_rules() {
    ui::wrapped_text(rules_path_.empty() ? tr("The built-in rules (no rules file).")
                     : rules_file_found_ ? trf("Rules file: %s", utf8(rules_path_).c_str()).c_str()
                                         : trf("Rules file: %s (none yet: the built-in rules)", utf8(rules_path_).c_str()).c_str());
    for (const auto& e : rules_errors_) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.40f, 1.0f));
        ui::wrapped_text(e.c_str());
        ImGui::PopStyleColor();
    }
    if (!rules_path_.empty()) {
        if (ImGui::Button(tr("Save to the file"))) {
            std::string error;
            rules_status_ = save_rules(rules_path_, rules_, error) ? trf("saved: %s", utf8(rules_path_).c_str()) : error;
            if (error.empty()) rules_file_found_ = true;
        }
        ui::same_line_for(tr("Read the file again"));
        if (ImGui::Button(tr("Read the file again"))) {
            load_rules_file(rules_path_);
            rules_status_ = tr("read again");
        }
        ui::same_line_for(tr("The built-in rules"));
    }
    if (ImGui::Button(tr("The built-in rules"))) {
        rules_ = default_rules();
        rules_errors_.clear();
        reanalyse();
        rules_status_ = tr("the built-in rules (the file unchanged until saved)");
    }
    if (!rules_status_.empty()) ui::wrapped_text(rules_status_.c_str());
    ui::wrapped_hint(tr("A rule \"by the testers' data\" is as the testers who drive for real told it; \"openRTS's own\" is openRTS's measure, not a decoding standard's. New rules of the same checks: the file (docs/tape.md, \"Automatic analysis\")."));
    ui::wrapped_text(trf("The tape is taken for: %s.", kind_text().c_str()).c_str());
    ui::wrapped_hint(tr("\"Waits for the testers' data\": openRTS's thresholds for now, or none. The norms differ for freight, passenger trains and multiple units: a threshold given for a kind (\"by the kind of traffic\") is that kind's; one not set for the tape's kind keeps its rule silent."));

    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                      ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##tape_rules", 4, flags)) return;
    const float font = ImGui::GetFontSize();
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("rule"), ImGuiTableColumnFlags_WidthFixed, font * 18.0f);
    ImGui::TableSetupColumn(tr("whose"), ImGuiTableColumnFlags_WidthFixed, font * 10.0f);
    ImGui::TableSetupColumn(tr("what it finds"), ImGuiTableColumnFlags_WidthFixed, font * 30.0f);
    ImGui::TableSetupColumn(tr("thresholds"), ImGuiTableColumnFlags_WidthFixed, font * 30.0f);
    ImGui::TableHeadersRow();
    bool changed = false;
    for (std::size_t k = 0; k < rules_.size(); ++k) {
        auto& rule = rules_[k];
        const auto* check = find_check(rule.check);
        ImGui::PushID(static_cast<int>(k));
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        changed |= ui::wrapped_checkbox(tr(rule.title.c_str()), &rule.enabled);
        ImGui::TableSetColumnIndex(1);
        ui::wrapped_text(source_text(rule.source));
        if (rule.pending) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.80f, 0.35f, 1.0f));
            ui::wrapped_text(tr("waits for the testers' data"));
            ImGui::PopStyleColor();
        }
        ui::wrapped_hint(rule.severity == Severity::note ? tr("a note") : rule.severity == Severity::warning ? tr("a remark (lighter)") : tr("a violation"));
        if (!rule.kinds.empty()) {
            std::string only;
            for (const auto kind : rule.kinds) only += (only.empty() ? "" : ", ") + std::string(train_kind_title(kind));
            ui::wrapped_hint(trf("only: %s", only.c_str()).c_str());
        }
        ImGui::TableSetColumnIndex(2);
        if (check) {
            ui::wrapped_text(tr(check->description));
            ui::wrapped_hint(trf("value: %s", tr(check->value)).c_str());
        }
        ImGui::TableSetColumnIndex(3);
        if (check) {
            // A value set (or emptied: unset) in a list of {name, value}.
            const auto put = [](std::vector<std::pair<std::string, double>>& list, const char* name, const double value) {
                auto at = std::find_if(list.begin(), list.end(), [&](const auto& q) { return q.first == name; });
                if (std::isnan(value)) {
                    if (at != list.end()) list.erase(at);
                } else if (at != list.end()) {
                    at->second = value;
                } else {
                    list.emplace_back(name, value);
                }
            };
            bool open = false; // thresholds with no built-in number
            for (const auto& p : check->params) {
                if (std::isnan(p.value)) {
                    open = true;
                    continue;
                }
                double value = rule.param(p.name);
                ImGui::SetNextItemWidth(font * 5.0f);
                if (threshold_input((std::string("##") + p.name).c_str(), value, tr("not set"))) {
                    put(rule.params, p.name, std::isnan(value) ? p.value : value);
                    changed = true;
                }
                ImGui::SameLine();
                ui::wrapped_text(tr(p.label));
            }
            // By the kind of traffic: each kind's own (empty: the rule's).
            const bool given = !rule.by_kind.empty();
            if (ImGui::TreeNodeEx(tr("by the kind of traffic"), open || given ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
                for (const auto kind : train_kinds) {
                    auto own = std::find_if(rule.by_kind.begin(), rule.by_kind.end(), [&](const auto& b) { return b.first == kind; });
                    if (kind == TrainKind::other && own == rule.by_kind.end()) continue;
                    ImGui::PushID(static_cast<int>(kind));
                    ui::wrapped_text(train_kind_title(kind));
                    if (rule.pending_for(kind)) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.80f, 0.35f, 1.0f));
                        ui::wrapped_text(tr("may yet change (taken as a passenger train's for now)"));
                        ImGui::PopStyleColor();
                    }
                    for (const auto& p : check->params) {
                        double value = std::numeric_limits<double>::quiet_NaN();
                        if (own != rule.by_kind.end())
                            for (const auto& [name, number] : own->second)
                                if (name == p.name) value = number;
                        const double base = rule.param(p.name);
                        const std::string unset = std::isnan(base) ? std::string(tr("not set")) : trf("%g", base);
                        ImGui::SetNextItemWidth(font * 5.0f);
                        if (threshold_input((std::string("##") + p.name).c_str(), value, unset.c_str())) {
                            if (own == rule.by_kind.end()) {
                                rule.by_kind.emplace_back(kind, std::vector<std::pair<std::string, double>>{});
                                own = rule.by_kind.end() - 1;
                            }
                            put(own->second, p.name, value);
                            changed = true;
                        }
                        ImGui::SameLine();
                        ui::wrapped_text(tr(p.label));
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            if (!rule.applies_to(kind_)) ui::wrapped_hint(tr("Not for the tape's kind of traffic."));
            else if (rule.silent_for(kind_)) ui::wrapped_hint(tr("Silent on this tape: no thresholds for its kind of traffic."));
            else if (check->shows_facts) ui::wrapped_hint(tr("What it finds is a fact (a note); a violation only out of the norms given for the tape's kind."));
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (changed) {
        reanalyse();
        rules_status_ = tr("changed (not in the file until saved)");
    }
}

} // namespace openrts::tape
