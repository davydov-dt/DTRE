// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "autosave.hpp"

#include <openrts/core/hash.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <ctime>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace look = ui::look;

namespace {

// A frame's time for the copy: a thirtieth of it, within these.
constexpr std::chrono::milliseconds slice_least{1}, slice_most{8};
constexpr const char* question_id = "###autosave_question";
constexpr std::size_t most_waiting = 4; // parts in memory the disk has not taken yet

std::uint64_t signature_of(const std::vector<UnsavedPart>& parts) {
    core::HashBuilder hash;
    for (const auto& part : parts) hash.add(part.unit.kind).add(part.unit.name).add(part.version);
    const auto digest = hash.digest();
    return (std::max)(digest[0] ^ digest[1], std::uint64_t{1});
}

// "14:32"; of another day: "25.12, 14:32".
std::string time_words(const std::int64_t time) {
    const auto at = static_cast<std::time_t>(time), now = std::time(nullptr);
    std::tm then{}, today{};
#ifdef _WIN32
    localtime_s(&then, &at);
    localtime_s(&today, &now);
#else
    localtime_r(&at, &then);
    localtime_r(&now, &today);
#endif
    char text[40];
    std::strftime(text, sizeof text, then.tm_yday == today.tm_yday && then.tm_year == today.tm_year ? "%H:%M" : "%d.%m, %H:%M", &then);
    return text;
}

} // namespace

Autosave::Autosave(Work work, std::string version, const double every)
    : work_(std::move(work)), version_(std::move(version)), every_(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(every))) {}

void Autosave::follow(const project::Project* project) {
    const auto root = project ? project->root : std::filesystem::path();
    if (root == root_ && static_cast<bool>(store_) == static_cast<bool>(project)) return;
    // Another project: this one's work was saved or let go before.
    if (store_) forget();
    store_.reset();
    waiting_.reset();
    old_.clear();
    copied_ = 0;
    since_.reset();
    copying_ = hurry_ = told_ = in_copy_ = false;
    last_ = {};
    root_ = root;
    if (!project) return;
    store_ = std::make_unique<project::AutosaveStore>(*project, version_);
    store_->look();
}

void Autosave::forget() {
    if (!store_) return;
    if (std::exchange(kept_, false) || copying_) store_->forget();
    put_.clear();
    put_back_lock_.reset();
    store_->remove(std::exchange(put_back_, {}));
    copying_ = false;
    last_.time = 0;
    last_.parts = 0;
}

void Autosave::take_results() {
    if (auto found = store_->take_found()) {
        for (const auto& line : found->log) work_.say(line);
        old_.insert(old_.end(), found->old.begin(), found->old.end());
        waiting_ = std::move(found->copy);
    }
    for (const auto& done : store_->take_done()) {
        last_.error = done.error;
        if (!done.error.empty()) {
            // Tried again when as long has gone by; said once.
            put_.clear();
            copied_ = 0;
            since_ = Clock::now();
            if (!std::exchange(told_, true)) {
                work_.say(trf("Autosave: no copy was made: %s", done.error.c_str()));
                look::toast(look::Icon::warning, trf("Autosave: no copy was made: %s", done.error.c_str()), look::Tone::warn, 6.0f);
            }
            continue;
        }
        told_ = false;
        ++last_.copies;
        last_.time = static_cast<std::int64_t>(std::time(nullptr));
        last_.files = done.files;
        last_.bytes = done.bytes;
        put_back_lock_.reset();
        store_->remove(std::exchange(put_back_, {}));
        store_->remove(std::exchange(old_, {}));
    }
}

bool Autosave::copy(const std::vector<UnsavedPart>& parts, const std::uint64_t signature, const Until until, const bool patient) {
    std::vector<project::AutosaveStore::Entry> entries;
    entries.reserve(parts.size());
    std::map<project::AutosaveUnit, std::uint64_t> put;
    for (const auto& part : parts) {
        const auto held = put_.find(part.unit);
        if (held == put_.end() || held->second != part.version) {
            if (!patient && store_->putting() >= most_waiting) return false;
            auto make = work_.files(part, until);
            if (!make) {
                if (Clock::now() >= until) return false;
                continue; // nobody's any longer
            }
            store_->put(part.unit, part.version, std::move(make));
            put_[part.unit] = part.version;
            kept_ = true;
            if (Clock::now() >= until) return false; // the rest, and the list, with the next frame
        }
        put.emplace(part.unit, part.version);
        entries.push_back({part.unit, part.version, part.note});
    }
    last_.parts = entries.size();
    put_ = std::move(put);
    store_->commit(std::move(entries), work_.ties());
    copied_ = signature;
    return true;
}

void Autosave::update(const AutosaveFrame& frame) {
    follow(frame.project);
    live_ = frame.live;
    if (!store_) return;
    take_results();
    const auto began = Clock::now();
    const auto slice = std::clamp<Clock::duration>((began - std::exchange(last_update_, began)) / 30, slice_least, slice_most);
    if (!copying_ && !hurry_ && began < next_look_) return;
    next_look_ = began + std::chrono::milliseconds(250);
    std::vector<UnsavedPart> parts;
    work_.parts(parts);
    in_copy_ = parts.empty();
    if (in_copy_) {
        // All saved (the world with nothing changed in it: it is there to say so).
        if (frame.live || !kept_) forget();
        copied_ = 0;
        since_.reset();
        copying_ = hurry_ = false;
        return;
    }
    const auto signature = signature_of(parts);
    if (signature == copied_) {
        in_copy_ = true;
        since_.reset();
        copying_ = hurry_ = false;
        return;
    }
    if (!since_) since_ = began;
    if (!copying_ && !hurry_ && began - *since_ < every_) return;
    if (frame.busy) return;
    if (!copying_) slowest_ms_ = 0.0;
    copying_ = true;
    const bool whole = copy(parts, signature, began + slice, false);
    slowest_ms_ = (std::max)(slowest_ms_, std::chrono::duration<double, std::milli>(Clock::now() - began).count());
    if (!whole) return;
    last_.slowest_ms = slowest_ms_;
    since_.reset();
    copying_ = hurry_ = false;
}

void Autosave::let_go() {
    if (!store_) return;
    std::vector<UnsavedPart> parts;
    work_.parts(parts);
    kept_ = kept_ || copying_;
    forget();
    copied_ = parts.empty() ? 0 : signature_of(parts);
    since_.reset();
    copying_ = hurry_ = false;
}

void Autosave::finish(const bool busy) {
    if (!store_) return;
    std::vector<UnsavedPart> parts;
    work_.parts(parts);
    if (parts.empty()) {
        forget();
    } else if (const auto signature = signature_of(parts); signature != copied_ && !busy) {
        (void)copy(parts, signature, Until::max(), true);
        store_->wait();
        take_results();
    }
    store_.reset(); // what it was asked for is done first
}

void Autosave::wait() {
    if (store_) store_->wait();
}

std::string Autosave::answer(const bool put_back) {
    if (!waiting()) return tr("no copy waits for an answer");
    if (!put_back) {
        old_.push_back(waiting_->folder);
        waiting_.reset();
        return {};
    }
    bool whole = true;
    if (auto error = work_.restore(*waiting_, whole); !error.empty()) return error;
    work_.say(trf("Autosave: the changes of %s are put back, not saved yet", time_words(waiting_->time).c_str()));
    // What was not put back is still there for the next time.
    if (whole) {
        put_back_.push_back(waiting_->folder);
        put_back_lock_ = waiting_->lock;
    }
    waiting_.reset();
    hurry_ = true;
    return {};
}

void Autosave::draw(const bool may_ask) {
    if (!waiting()) {
        // Answered elsewhere (MCP), or not the time for it any longer: not
        // left up unseen, a modal window would still hold the mouse.
        if (ImGui::IsPopupOpen(question_id) && look::begin_dialog(question_id, 520.0f)) {
            ImGui::CloseCurrentPopup();
            look::end_dialog();
        }
        return;
    }
    const std::string title = trf("Changes of %s were not saved", time_words(waiting_->time).c_str()) + question_id;
    if (!ImGui::IsPopupOpen(title.c_str())) {
        if (!may_ask) return;
        error_.clear();
        ImGui::OpenPopup(title.c_str());
    }
    if (!look::begin_dialog(title.c_str(), 520.0f)) return;
    const auto count = [&](const std::string_view kind, const std::string_view other = {}) {
        return static_cast<std::size_t>(std::count_if(waiting_->parts.begin(), waiting_->parts.end(), [&](const project::AutosavePart& part) {
            return part.unit.kind == kind || (!other.empty() && part.unit.kind == other);
        }));
    };
    if (const auto n = count("scene", "lamps"); n > 0) ImGui::BulletText("%s", trf("the world's objects: files %zu", n).c_str());
    if (const auto n = count("terrain"); n > 0) ImGui::BulletText("%s", trf("the ground: tiles %zu", n).c_str());
    if (const auto n = count("scatter"); n > 0) ImGui::BulletText("%s", trf("the trees: tiles %zu", n).c_str());
    for (const auto& part : waiting_->parts)
        if (part.unit.kind == "consist") ImGui::BulletText("%s", trf("the consist \"%s\"", part.unit.name.c_str()).c_str());
    if (const auto n = count("model", "material"); n > 0) ImGui::BulletText("%s", trf("models' looks: files %zu", n).c_str());
    if (const auto n = count("car"); n > 0) ImGui::BulletText("%s", trf("the cars' data: files %zu", n).c_str());
    if (!waiting_->newer.empty()) look::hint(trf("Saved later, left as they are: %zu", waiting_->newer.size()).c_str());
    if (!error_.empty()) look::note(look::Icon::error, error_.c_str(), look::Tone::bad);
    const auto choice = look::dialog_buttons(tr("Put them back"), tr("Open what was saved"));
    if (choice == look::DialogChoice::ok) error_ = answer(true);
    else if (choice == look::DialogChoice::cancel) error_ = answer(false);
    if (!waiting_) ImGui::CloseCurrentPopup();
    look::end_dialog();
}

} // namespace openrts::editor
