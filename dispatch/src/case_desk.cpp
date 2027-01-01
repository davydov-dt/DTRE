// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The cases of wrong signals at a console (case_desk.hpp).

#include "case_desk.hpp"

#include <openrts/core/core.hpp>
#include <openrts/dispatch/console.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

#include <imgui.h>

namespace openrts::dispatch {

namespace sg = signalling;
namespace sim = signalling::sim;
namespace fs = std::filesystem;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

constexpr std::size_t lines_kept = 6; // the lines' texts beside the files, the newest

[[nodiscard]] std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()) : std::string();
}
[[nodiscard]] bool write_file(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    return static_cast<bool>(out);
}
[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto u = path.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}
[[nodiscard]] std::string stamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &local);
    return text;
}
// A file's name a server gave: its letters alone, never a way to another folder.
[[nodiscard]] std::string safe_name(const std::string& name) {
    std::string out;
    for (const char c : name)
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.') out += c;
    while (out.starts_with('.')) out.erase(0, 1);
    return out.ends_with(".json5") ? out : "case-" + stamp() + ".json5";
}
[[nodiscard]] fs::path line_file(const fs::path& records, const std::string& hash) { return records / "lines" / (hash + ".json5"); }
[[nodiscard]] std::string size_text(const std::uint64_t bytes) { return trf("%.1f MB", static_cast<double>(bytes) / 1048576.0); }
[[nodiscard]] std::string lights_words(const std::string& key) { return key.empty() ? std::string("-") : sg::lights_text(sg::lights_from(key)); }
[[nodiscard]] std::string aspect_words(const std::string& key) {
    const auto a = sg::aspect_from(key);
    return a ? sg::aspect_text(*a) : std::string("-");
}

} // namespace

void CaseDesk::say(std::string text, const bool good) {
    said_ = std::move(text);
    good_ = good;
}

void CaseDesk::report(std::string signal) {
    report_open_ = true;
    report_asked_ = std::move(signal);
    report_signal_ = sg::SignalId::none;
    reported_.clear();
    said_.clear();
    words_[0] = 0;
    expected_ = 0;
}

// --- The line a text is of

void CaseDesk::keep_line(const Host& host, const sim::Line& line) {
    if (!line.files || line.route.empty() || host.records.empty()) return;
    const auto file = line_file(host.records, line.infra->hash);
    std::error_code ec;
    if (fs::exists(file, ec)) return;
    auto v = sg::canon::object();
    sg::canon::put(v, "main", sg::canon::text(line.files->main));
    auto texts = sg::canon::object();
    for (const auto& [name, text] : line.files->texts) sg::canon::put(texts, name, sg::canon::text(text));
    sg::canon::put(v, "texts", std::move(texts));
    if (!write_file(file, sg::canonical_text(v))) return;
    // The oldest go: they are only copies of what a server gives again.
    std::vector<std::pair<fs::file_time_type, fs::path>> all;
    for (const auto& entry : fs::directory_iterator(file.parent_path(), ec))
        if (entry.path().extension() == ".json5") all.emplace_back(entry.last_write_time(ec), entry.path());
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (std::size_t i = lines_kept; i < all.size(); ++i) fs::remove(all[i].second, ec);
}

std::shared_ptr<const sim::Line> CaseDesk::kept_line(const Host& host, const std::string& hash) const {
    if (host.records.empty() || hash.empty() || hash.find_first_not_of("0123456789abcdef") != std::string::npos) return nullptr;
    const auto text = read_file(line_file(host.records, hash));
    if (text.empty()) return nullptr;
    const auto parsed = core::json5::parse(text);
    const auto* texts = parsed.ok() && parsed.value->is_object() ? parsed.value->find("texts") : nullptr;
    if (!texts || !texts->is_object()) return nullptr;
    sim::LineFiles files;
    files.main = sg::canon::string(parsed.value->find("main"));
    for (const auto& [name, value] : texts->members)
        if (value.is_string()) files.texts.emplace_back(name, value.string);
    auto loaded = sim::load_line(std::move(files));
    return loaded.ok() && loaded.line->infra->hash == hash ? loaded.line : nullptr;
}

void CaseDesk::look(std::string text, std::string name) {
    text_ = std::move(text);
    name_ = std::move(name);
    find_ = true;
    said_.clear();
}

void CaseDesk::find_line(const Host& host) {
    find_ = false;
    if (auto error = sg::looked_at_line(text_, line_hash_, line_route_); !error.empty()) {
        say(trf("%s: %s", name_.c_str(), error.c_str()), false);
        list_open_ = true;
        return;
    }
    auto line = host.line && host.line->infra->hash == line_hash_ ? host.line : host.line_of ? host.line_of(line_hash_) : nullptr;
    if (!line) line = kept_line(host, line_hash_);
    if (line) return begin(host, std::move(line), {});
    if (host.build && !line_route_.empty()) {
        line_job_ = std::async(std::launch::async, [build = host.build, route = line_route_] { return build(route); });
        say(trf("The map of «%s» is being built from the installed game...", line_route_.c_str()), true);
        list_open_ = true;
        return;
    }
    say(trf("%s: its map is not here (%s). Connect to the server it is of, or open that route once in «Файл» › «Маршрут RTS…».", name_.c_str(),
            line_route_.empty() ? line_hash_.c_str() : line_route_.c_str()),
        false);
    list_open_ = true;
}

void CaseDesk::begin(const Host& host, std::shared_ptr<const sim::Line> line, std::string note) {
    sg::SignalCase one;
    if (auto error = sg::read_looked_at(text_, line->infra, one); !error.empty()) {
        say(trf("%s: %s", name_.c_str(), error.c_str()), false);
        list_open_ = true;
        return;
    }
    const auto add = [&](const std::string& more) { note += (note.empty() ? "" : " ") + more; };
    const auto& h = one.head;
    if (one.history.rules != sg::rules_version)
        add(trf("It was made by rules %d, this program has rules %d: openRTS's side may differ from what it was.", one.history.rules, sg::rules_version));
    if (h.infra == line->infra->hash && !h.program.empty() && h.roads != sg::roads_hash(*line->infra)) add(tr("The level crossings of the map are not those of the server's: their part is not to be trusted."));
    if (one.history.cut_short) add(tr("The server's memory held less than five minutes of it."));
    if (h.tick == one.history.base.tick() && one.history.end == one.history.base.tick()) add(tr("A snapshot is one moment: there is nothing to play."));
    review_ = std::make_unique<CaseReview>(std::move(line), std::move(one), name_, std::move(note), host.records.empty() ? fs::path() : host.records / "tests");
    text_.clear();
    list_open_ = false;
    report_open_ = false;
}

// --- The server's answers

void CaseDesk::answers(const Host& host) {
    if (!host.remote) {
        server_told_ = false;
        waiting_ = false;
        return;
    }
    using What = sg::CaseAsk::What;
    for (auto& a : host.remote->take_cases()) {
        waiting_ = false;
        if (!a.error.empty()) {
            say(a.error, false);
            continue;
        }
        if (a.what == What::report) {
            reported_ = a.file;
            say(trf("The server has written it down: %s", a.file.c_str()), true);
            server_told_ = false;
        } else if (a.what == What::list) {
            server_ = std::move(a.cases);
            server_told_ = true;
        } else {
            if (host.line) keep_line(host, *host.line);
            const auto name = a.what == What::history ? "history-" + stamp() + ".json5" : safe_name(a.file);
            if (!host.records.empty() && !write_file(host.records / name, a.text)) say(trf("Cannot write %s", utf8(host.records / name).c_str()), false);
            files_at_ = -100.0;
            look(std::move(a.text), name);
        }
    }
}

void CaseDesk::send(const Host& host) {
    if (!host.remote || !host.line || report_signal_ == sg::SignalId::none) return;
    sg::CaseAsk ask{.what = sg::CaseAsk::What::report, .signal = host.line->infra->at(report_signal_).key, .words = sg::case_words(words_)};
    if (expected_ > 0) ask.expected = std::string(sg::aspect_key(sg::case_aspects()[static_cast<std::size_t>(expected_ - 1)]));
    host.remote->ask_case(ask);
    waiting_ = true;
    say(tr("Sent, the server is writing it down..."), true);
}

// --- The windows

void CaseDesk::report_window(const Host& host) {
    if (!report_open_ || !host.line) return;
    const auto& in = *host.line->infra;
    if (!report_asked_.empty() || (report_signal_ != sg::SignalId::none && ix(report_signal_) >= in.signals.size())) {
        report_signal_ = in.signal(std::exchange(report_asked_, {}));
        if (report_signal_ != sg::SignalId::none) report_station_ = in.at(report_signal_).station;
    }
    if (report_station_ == sg::StationId::none || ix(report_station_) >= in.stations.size()) report_station_ = host.station != sg::StationId::none ? host.station : static_cast<sg::StationId>(0);
    const ImVec2 at = work_centre();
    ImGui::SetNextWindowPos(at, ImGuiCond_Appearing, {0.5f, 0.5f});
    // As high as its rows: the server's answer comes under them.
    ImGui::SetNextWindowSize({std::min(520.0f, ImGui::GetMainViewport()->WorkSize.x - 20.0f), 0.0f}, ImGuiCond_Always);
    if (begin_floating((std::string(tr("A wrong signal")) + "###scb_report").c_str(), &report_open_, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings)) {
        float label = 0.0f;
        for (const char* text : {tr("Station"), tr("Signal"), tr("openRTS shows"), tr("Should show"), tr("What is wrong")}) label = std::max(label, ImGui::CalcTextSize(text).x);
        label += ImGui::GetStyle().WindowPadding.x + 16.0f;
        const auto row = [&](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SameLine(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
        };
        row(tr("Station"));
        if (ImGui::BeginCombo("##station", in.at(report_station_).name.c_str(), ImGuiComboFlags_HeightLarge)) {
            for (std::size_t i = 0; i < in.stations.size(); ++i)
                if (ImGui::Selectable(in.stations[i].name.c_str(), ix(report_station_) == i)) {
                    report_station_ = static_cast<sg::StationId>(i);
                    report_signal_ = sg::SignalId::none;
                }
            ImGui::EndCombo();
        }
        row(tr("Signal"));
        const std::string chosen = report_signal_ == sg::SignalId::none ? std::string(tr("choose a signal")) : sg::signal_full_name(in, report_signal_);
        if (ImGui::BeginCombo("##signal", chosen.c_str(), ImGuiComboFlags_HeightLarge)) {
            for (std::size_t i = 0; i < in.signals.size(); ++i) {
                const auto& s = in.signals[i];
                const bool here = s.station != sg::StationId::none ? s.station == report_station_
                                  : s.stretch != sg::StretchId::none && (in.at(s.stretch).a == report_station_ || in.at(s.stretch).b == report_station_);
                if (here && ImGui::Selectable(sg::signal_full_name(in, static_cast<sg::SignalId>(i)).c_str(), ix(report_signal_) == i)) report_signal_ = static_cast<sg::SignalId>(i);
            }
            ImGui::EndCombo();
        }
        if (report_signal_ != sg::SignalId::none && host.client && host.client->mirror.valid) {
            row(tr("openRTS shows"));
            ImGui::TextUnformatted(sg::aspect_text(host.client->state().signals[ix(report_signal_)].shown).c_str());
        }
        row(tr("Should show"));
        const auto& aspects = sg::case_aspects();
        const auto name = [&](const int i) { return i == 0 ? std::string(tr("I do not know")) : sg::aspect_text(aspects[static_cast<std::size_t>(i - 1)]); };
        if (ImGui::BeginCombo("##expected", name(expected_).c_str(), ImGuiComboFlags_HeightLarge)) {
            for (int i = 0; i <= static_cast<int>(aspects.size()); ++i)
                if (ImGui::Selectable(name(i).c_str(), i == expected_)) expected_ = i;
            ImGui::EndCombo();
        }
        row(tr("What is wrong"));
        ImGui::InputText("##words", words_, sizeof words_);
        ImGui::BeginDisabled(waiting_ || report_signal_ == sg::SignalId::none || !host.remote || !reported_.empty());
        if (ImGui::Button(tr("Report it"))) send(host);
        ImGui::EndDisabled();
        if (!reported_.empty() && host.remote) {
            ui::same_line_for(tr("Look at it"));
            ImGui::BeginDisabled(waiting_);
            if (ImGui::Button(tr("Look at it"))) {
                host.remote->ask_case({.what = sg::CaseAsk::What::open, .file = reported_});
                waiting_ = true;
            }
            ImGui::EndDisabled();
        }
        if (!said_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(good_ ? Tone::ok : Tone::error));
            ui::wrapped_text(said_.c_str());
            ImGui::PopStyleColor();
        }
        if (!host.remote) ui::wrapped_hint(tr("No server that takes such reports."));
    }
    ImGui::End();
}

void CaseDesk::list_window(const Host& host, const Fonts&, const double time) {
    if (list_open_ && !list_was_) files_at_ = -100.0;
    if (list_open_ && !list_was_ && host.remote && !server_told_) {
        host.remote->ask_case({.what = sg::CaseAsk::What::list});
        waiting_ = true;
    }
    list_was_ = list_open_;
    if (!list_open_) return;
    if (time - files_at_ > 5.0 && !host.records.empty()) {
        files_at_ = time;
        files_.clear();
        std::error_code ec;
        std::vector<std::pair<fs::file_time_type, File>> found;
        for (const auto& entry : fs::directory_iterator(host.records, ec)) {
            const auto name = utf8(entry.path().filename());
            if (!entry.is_regular_file(ec) || !name.ends_with(".json5")) continue;
            if (!name.starts_with("case-") && !name.starts_with("history-") && !name.starts_with("snapshot-")) continue;
            found.push_back({entry.last_write_time(ec), {entry.path(), name, entry.file_size(ec)}});
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (std::size_t i = 0; i < found.size() && i < 100; ++i) files_.push_back(std::move(found[i].second));
    }
    const ImVec2 at = work_centre();
    ImGui::SetNextWindowPos(at, ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(1000.0f, work_size().x * 0.9f), std::min(600.0f, work_size().y * 0.85f)}, ImGuiCond_Appearing);
    if (begin_floating((std::string(tr("Wrong signals: the cases")) + "###scb_cases").c_str(), &list_open_, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings)) {
        if (!said_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(good_ ? Tone::ok : Tone::error));
            ui::wrapped_text(said_.c_str());
            ImGui::PopStyleColor();
        }
        const auto flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
        const float half = std::max(120.0f, (ImGui::GetContentRegionAvail().y - 5.0f * ImGui::GetFrameHeightWithSpacing()) / 2.0f);
        ImGui::SeparatorText(tr("On the server"));
        if (!host.remote) {
            ui::wrapped_hint(tr("No server that keeps such cases is connected."));
        } else {
            ImGui::BeginDisabled(waiting_);
            if (ImGui::Button(tr("The line's last five minutes"))) {
                host.remote->ask_case({.what = sg::CaseAsk::What::history});
                waiting_ = true;
                said_.clear();
            }
            ui::same_line_for(tr("Read the list again"));
            if (ImGui::Button(tr("Read the list again"))) {
                host.remote->ask_case({.what = sg::CaseAsk::What::list});
                waiting_ = true;
                said_.clear();
            }
            ui::same_line_for(tr("Report a wrong signal…"));
            if (ImGui::Button(tr("Report a wrong signal…"))) report({});
            if (waiting_) ImGui::TextUnformatted(tr("The server is asked..."));
            else if (server_told_ && server_.empty()) ImGui::TextDisabled("%s", tr("no cases yet"));
            if (!server_.empty() && ImGui::BeginTable("##server", 7, flags, {0.0f, half})) {
                ImGui::TableSetupColumn("##open");
                ImGui::TableSetupColumn(tr("Written"));
                ImGui::TableSetupColumn(tr("Signal"));
                ImGui::TableSetupColumn(tr("The route"));
                ImGui::TableSetupColumn("openRTS");
                ImGui::TableSetupColumn(tr("Expected"));
                ImGui::TableSetupColumn(tr("What is wrong"));
                ImGui::TableHeadersRow();
                for (std::size_t i = 0; i < server_.size(); ++i) {
                    const auto& h = server_[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton(tr("look"))) {
                        host.remote->ask_case({.what = sg::CaseAsk::What::open, .file = h.file});
                        waiting_ = true;
                        said_.clear();
                    }
                    for (const auto& text : {h.made, h.station.empty() ? h.name : h.station + ", " + h.name, lights_words(h.game), aspect_words(h.native),
                                             h.expected.empty() ? std::string("-") : aspect_words(h.expected), h.words}) {
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(text.c_str());
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndDisabled();
        }
        ImGui::SeparatorText(tr("On this computer"));
        if (files_.empty()) ImGui::TextDisabled("%s", tr("none yet"));
        else if (ImGui::BeginTable("##files", 3, flags, {0.0f, std::max(120.0f, ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeightWithSpacing() * 2.0f)})) {
            std::string open;
            fs::path from;
            for (std::size_t i = 0; i < files_.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::SmallButton(tr("look"))) open = files_[i].name, from = files_[i].path;
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(files_[i].name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(size_text(files_[i].bytes).c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
            if (!open.empty()) look(read_file(from), open);
        }
        ui::wrapped_hint(utf8(host.records).c_str());
    }
    ImGui::End();
}

void CaseDesk::draw(const Host& host, const Fonts& fonts, const double time, const double dt, const bool still) {
    answers(host);
    if (line_job_.valid() && line_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto built = line_job_.get();
        if (!built.ok()) {
            say(trf("%s: its map is not here: %s", name_.c_str(), built.error.c_str()), false);
        } else if (built.line->infra->hash != line_hash_) {
            say(trf("%s: the route «%s» installed here is of another version than the server's: its map differs. Connect to that server to look at the case.", name_.c_str(),
                    line_route_.c_str()),
                false);
        } else {
            said_.clear();
            begin(host, std::move(built.line), {});
        }
    }
    if (find_) find_line(host);
    list_window(host, fonts, time);
    report_window(host);
    if (review_ && !review_->draw(fonts, time, dt, still, host.trainer)) review_.reset();
}

void CaseDesk::perform(const Host& host, const std::string& action) {
    const auto colon = action.find(':');
    const std::string what = action.substr(0, colon), rest = colon == std::string::npos ? std::string() : action.substr(colon + 1);
    if (what == "list") {
        list_open_ = true;
    } else if (what == "report") {
        report(rest);
    } else if (what == "expected") {
        const auto& aspects = sg::case_aspects();
        for (std::size_t i = 0; i < aspects.size(); ++i)
            if (sg::aspect_key(aspects[i]) == rest) expected_ = static_cast<int>(i) + 1;
    } else if (what == "send") {
        std::snprintf(words_, sizeof words_, "%s", rest.c_str());
        send(host);
    } else if (what == "now" && host.remote) {
        host.remote->ask_case({.what = sg::CaseAsk::What::history});
        waiting_ = true;
    } else if (what == "fetch" && host.remote) {
        const auto file = !rest.empty() ? rest : !reported_.empty() ? reported_ : server_.empty() ? std::string() : server_.front().file;
        host.remote->ask_case({.what = sg::CaseAsk::What::open, .file = file});
        waiting_ = true;
    } else if (what == "open") {
        look(read_file(host.records / fs::path(std::u8string(rest.begin(), rest.end()))), rest);
    } else if (review_) {
        review_->perform(action);
    }
}

} // namespace openrts::dispatch
