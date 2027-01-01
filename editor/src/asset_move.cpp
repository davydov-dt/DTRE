// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "asset_move.hpp"

#include "fill_tools.hpp"
#include "project_work.hpp"
#include "terrain_tools.hpp"
#include "track_tools.hpp"

#include <openrts/assets/model_import.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/editor/car_data.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <set>
#include <tuple>

namespace openrts::editor {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

double seconds_now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// A file by its name: the disk may have its folders in another case than the
// editor writes them (Scenes/Tiles).
bool same_file(const project::Source& a, const project::Source& b) { return a.root == b.root && core::fold_case(a.path) == core::fold_case(b.path); }

project::FileChange* change_of(project::MovePlan& plan, const project::Source& file) {
    const auto it = std::find_if(plan.changes.begin(), plan.changes.end(), [&](const auto& c) { return same_file(c.file, file); });
    return it == plan.changes.end() ? nullptr : &*it;
}

using Names = std::vector<std::optional<std::string>>;

// What a file on the disk did to its references, for one in memory with the
// same references; nullopt: it has others (changed and not saved).
std::optional<Names> as_on_disk(const project::FileChange& change, const std::vector<project::Reference>& held) {
    using Place = std::tuple<std::uint64_t, std::string, std::uint32_t>;
    const auto before = project::read_references(change.file, change.before), after = project::read_references(change.file, change.after);
    if (!before.error.empty() || !after.error.empty() || before.references.size() != held.size() || after.references.size() != held.size()) return std::nullopt;
    std::map<Place, std::size_t> at;
    for (std::size_t i = 0; i < before.references.size(); ++i) at[{before.references[i].object, before.references[i].what, before.references[i].nth}] = i;
    Names out(held.size());
    for (std::size_t i = 0; i < held.size(); ++i) {
        const auto it = at.find({held[i].object, held[i].what, held[i].nth});
        if (it == at.end() || before.references[it->second].text != held[i].text) return std::nullopt;
        if (const auto& now = after.references[it->second].text; now != held[i].text) out[i] = now;
    }
    return out;
}

std::size_t references_of(const project::MovePlan& plan) {
    std::size_t n = 0;
    for (const auto& c : plan.changes) n += c.references;
    return n;
}

// The same change: the files that go, every file rewritten to the letter,
// the references left, the files not known.
bool same_change(const project::MovePlan& a, const project::MovePlan& b) {
    if (a.files != b.files || a.changes.size() != b.changes.size() || a.left.size() != b.left.size() || a.unread != b.unread) return false;
    for (std::size_t i = 0; i < a.changes.size(); ++i)
        if (a.changes[i].file != b.changes[i].file || a.changes[i].before != b.changes[i].before || a.changes[i].after != b.changes[i].after) return false;
    for (std::size_t i = 0; i < a.left.size(); ++i)
        if (a.left[i].file != b.left[i].file || a.left[i].text != b.left[i].text || a.left[i].leads_after != b.left[i].leads_after) return false;
    return true;
}

// A text of any length typed (an ImGui field needs a buffer of its own).
// A path's field. `name_chosen`: the name alone (no folders, no ending) is
// marked once the field has the keys, so typing gives a new name.
bool path_field(const char* id, std::string& text, bool& name_chosen) {
    static std::array<char, 1024> buffer;
    std::snprintf(buffer.data(), buffer.size(), "%s", text.c_str());
    const auto mark = [](ImGuiInputTextCallbackData* data) {
        auto& wanted = *static_cast<bool*>(data->UserData);
        if (!wanted) return 0;
        wanted = false;
        const std::string_view path(data->Buf, static_cast<std::size_t>(data->BufTextLen));
        const auto slash = path.rfind('/');
        const auto from = slash == std::string_view::npos ? std::size_t{0} : slash + 1;
        const auto dot = path.find('.', from + 1);
        data->SelectionStart = static_cast<int>(from);
        data->SelectionEnd = data->CursorPos = static_cast<int>(dot == std::string_view::npos ? path.size() : dot);
        return 0;
    };
    if (!ImGui::InputText(id, buffer.data(), buffer.size(), ImGuiInputTextFlags_CallbackAlways, mark, &name_chosen)) return false;
    text = buffer.data();
    return true;
}

constexpr ImVec4 red = ui::look::colour::bad, yellow = ui::look::colour::warn; // the editor's palette

} // namespace

AssetMoves::~AssetMoves() {
    if (thread_.joinable()) thread_.join();
}

project::MoveOptions AssetMoves::options() const {
    project::MoveOptions out;
    out.in_game = AssetLinks::in_game(frame_.vfs, frame_.work->installation());
    return out;
}

// What the editor is in the middle of: the files stay till it ends.
std::string AssetMoves::why_busy() const {
    if (!frame_.work || !frame_.work->project()) return tr("no project is open");
    if (frame_.work->building() || frame_.work->converting()) return tr("the route is being built: when it ends");
    if ((frame_.world && frame_.world->stepping()) || (frame_.terrain && (frame_.terrain->stroking() || frame_.terrain->previewing())))
        return tr("an edit is under way: finish or cancel it");
    return {};
}

AssetMoves::Preview AssetMoves::with_unsaved(project::MovePlan plan) const {
    Preview out;
    if (plan.ok())
        for (const auto& file : AssetLinks::unsaved({.work = frame_.work, .world = frame_.world, .ground = frame_.terrain ? &frame_.terrain->tiles() : nullptr,
                                                     .scatter = frame_.fill ? &frame_.fill->field() : nullptr})) {
            std::size_t n = 0;
            for (const auto& r : file.references)
                if (r.what != project::kept_block_name && plan.names(file.file, r.look, r.text)) ++n;
            if (n > 0) out.unsaved.emplace_back(project::shown_name(file.file), n);
        }
    out.plan = std::move(plan);
    return out;
}

void AssetMoves::plan(Request request, std::function<void(Preview)> then) { jobs_.push_back({std::move(request), std::move(then)}); }

void AssetMoves::update(const Frame& frame) {
    frame_ = frame;
    if (thread_.joinable() && done_) {
        thread_.join();
        auto job = std::exchange(running_, std::nullopt);
        if (job) job->then(with_unsaved(std::move(finished_)));
    }
    if (!thread_.joinable() && !job_waits_ && !jobs_.empty() && frame_.links) {
        job_waits_ = true;
        frame_.links->when_ready([this](const AssetLinks::Links& links) {
            job_waits_ = false;
            if (jobs_.empty()) return;
            auto job = std::move(jobs_.front());
            jobs_.pop_front();
            if (!links || !frame_.work || !frame_.work->project()) {
                Preview none;
                none.plan.error = frame_.work && frame_.work->project() ? tr("the project's files could not be read") : tr("no project is open");
                job.then(std::move(none));
                return;
            }
            running_ = std::move(job);
            done_ = false;
            thread_ = std::jthread([this, links, how = options(), request = running_->request, project = *frame_.work->project()]() mutable {
                const core::LoadSlot load_slot;
                how.known = links.get();
                how.files_there = request.files_there;
                try {
                    finished_ = project::plan_move(project, request.moves, how);
                } catch (const std::exception& e) {
                    finished_ = {};
                    finished_.error = e.what();
                }
                done_ = true;
            });
        });
    }
    look_for_offers();
    // The moved files built: the game may look for them.
    if (!awaited_.empty() || held_since_ > 0.0) {
        const bool route = frame_.world && frame_.world->active() && frame_.vfs && frame_.work && frame_.work->project();
        const auto held = seconds_now() - held_since_;
        if (route && !frame_.work->building())
            std::erase_if(awaited_, [&](const core::VirtualPath& p) { return assets::exists(*frame_.vfs, p); });
        // A build has ended: the files it could not build are waited for no
        // longer, the game says what it misses; those it built are, however
        // long the game takes to see them.
        if (route && !frame_.work->building() && frame_.work->builds() != held_builds_) {
            held_builds_ = frame_.work->builds();
            const auto report = frame_.work->last_report();
            if (!report || !report->error.empty()) awaited_.clear();
            else
                for (const auto& source : report->sources)
                    if (source.state == project::SourceState::State::failed && source.source.root == project::Root::content)
                        std::erase_if(awaited_, [&](const core::VirtualPath& p) { return core::VirtualPath::parse("ROUTES/" + frame_.work->project()->id + "/" + source.source.path) == p; });
        }
        if (!route || (awaited_.empty() && held > 0.5 && !frame_.work->building()) || held > 30.0) {
            awaited_.clear();
            held_since_ = 0.0;
            if (frame_.world) frame_.world->hold(false);
        }
    }
}

// After a build: the files it knows to have been moved, those of them that
// references still name.
void AssetMoves::look_for_offers() {
    if (!frame_.work || !frame_.links) return;
    if (!frame_.work->project()) {
        offers_.clear();
        offers_of_ = 0;
        return;
    }
    if (frame_.work->builds() == offers_of_) return;
    offers_of_ = frame_.work->builds();
    auto moved = frame_.work->moved_outside();
    if (moved.empty()) {
        offers_.clear();
        return;
    }
    frame_.links->when_ready([this, moved = std::move(moved), of = offers_of_](const AssetLinks::Links& links) {
        if (!links || of != offers_of_) return;
        std::vector<std::string> gone;
        for (const auto& m : moved) gone.push_back(m.from);
        std::vector<Offer> now;
        for (const auto& lost : project::lost_files(*links, gone)) {
            if (lost.references == 0) continue; // MSTS files alone name it: nothing to rewrite
            const auto& m = *std::find_if(moved.begin(), moved.end(), [&](const auto& o) { return o.from == lost.file; });
            Offer offer{.from = m.from, .references = lost.references, .left = lost.left};
            for (const auto& to : m.to)
                if (links->content().has(to)) offer.to.push_back(to);
            if (offer.to.empty()) continue;
            // One: ready to be agreed to. Several: nobody chooses for the person.
            offer.chosen = offer.to.size() == 1 ? 0 : -1;
            const auto before = std::find_if(offers_.begin(), offers_.end(), [&](const Offer& o) { return o.from == offer.from && o.to == offer.to; });
            if (before != offers_.end()) offer.chosen = before->chosen;
            now.push_back(std::move(offer));
        }
        if (now.size() > offers_.size())
            frame_.work->say(trf("files moved outside the editor, their references lead nowhere: %zu (Assets: \"Fix the references...\")", now.size()));
        offers_ = std::move(now);
        offers_request_ = {};
        offers_preview_.reset();
    });
}

void AssetMoves::carry(Step& step, const project::MovePlan* undone) {
    auto& plan = step.done;
    const auto given = [&](const project::Source& file, const std::vector<project::Reference>& references) {
        Names out(references.size());
        for (std::size_t i = 0; i < references.size(); ++i)
            if (references[i].what != project::kept_block_name) out[i] = plan.names(file, references[i].look, references[i].text);
        return out;
    };
    const auto names = [&](const project::Source& file, const std::vector<project::Reference>& references) {
        // (In the plan under the file's name after it: a prefab may go itself.)
        const auto there = plan.names.moved(file);
        auto* change = change_of(plan, there);
        if (!undone) {
            auto out = given(file, references);
            // Not what the file on the disk has: noted for the way back.
            auto held = project::name_places(references, out);
            if (change ? change->places == held : held.empty()) return out;
            if (!change) {
                const auto bytes = project::read_whole(project::source_file(*frame_.work->project(), there)).value_or(std::string());
                change = &plan.changes.emplace_back(project::FileChange{.file = there, .before = bytes, .after = bytes});
            }
            change->held = std::move(held);
            return out;
        }
        // Neither there: the move did nothing to it.
        if (!change) return Names(references.size());
        const auto was = std::find_if(undone->changes.begin(), undone->changes.end(), [&](const auto& c) { return same_file(c.file, file); });
        // Held otherwise than on the disk: by its own places. An edit not
        // saved may read as the file does after the move, and is not the move's.
        if (was != undone->changes.end() && was->held) return project::names_back(references, *was->held).texts;
        if (auto out = as_on_disk(*change, references)) return std::move(*out);
        return was == undone->changes.end() ? Names(references.size()) : project::names_back(references, was->places).texts;
    };
    // A brush is nobody's file.
    const auto of_tool = [&](std::vector<project::NamePlace>& places, const std::vector<project::Reference>& references) {
        auto out = undone ? project::names_back(references, places).texts : given({project::Root::project, project::project_file_name}, references);
        places = project::name_places(references, out);
        return out;
    };
    if (frame_.world && frame_.world->project())
        frame_.world->rename_files([&](const SceneKey& scene, const std::vector<project::Reference>& references) { return names(AssetLinks::source_of(*frame_.world, scene), references); },
                                   [&](const std::string& file) { return plan.names.moved(file); });
    if (frame_.terrain)
        frame_.terrain->rename_files([&](const TerrainKey* tile, const std::vector<project::Reference>& references) {
            return tile ? names(AssetLinks::source_of(tile->first, tile->second), references) : of_tool(step.brush, references);
        });
    if (frame_.fill)
        frame_.fill->rename_files([&](const ScatterField::TileKey* tile, const std::vector<project::Reference>& references) {
            return tile ? names(AssetLinks::scatter_source_of(tile->first, tile->second), references) : of_tool(step.fill, references);
        });
    if (frame_.cars) {
        std::vector<std::pair<std::string, std::string>> moved;
        for (const auto& m : plan.files) moved.emplace_back(m.from, m.to);
        frame_.cars->files_moved(moved);
    }
}

void AssetMoves::rest(Step& step) {
    step.texts.take(*frame_.work->project(), step.done);
    step.done.names = {};
    step.done.left.clear();
    step.done.warnings.clear();
    step.done.unread.clear();
}

void AssetMoves::after(const Step& step) {
    const auto& plan = step.done;
    auto& work = *frame_.work;
    work.files_moved(plan.files_there ? std::vector<project::FileMove>() : step.asked);
    // A track piece, or the model of one, under another name.
    const auto piece = [](const std::string& file) { return core::fold_case(file).ends_with(".trackpiece.json5"); };
    if (frame_.track
        && (std::any_of(plan.files.begin(), plan.files.end(), [&](const auto& m) { return piece(m.to); })
            || std::any_of(plan.changes.begin(), plan.changes.end(), [&](const auto& c) { return piece(c.file.path); })))
        frame_.track->reload_library();
    // The game looks for the new names once they are built.
    if (frame_.world && frame_.world->active() && frame_.vfs) {
        awaited_.clear();
        for (const auto& m : plan.files) {
            const auto low = core::fold_case(m.to); // MSTS content has ".S" too
            if (assets::model_file(low) == assets::ModelFile::none && !low.ends_with(".ace") && !low.ends_with(".png")) continue;
            if (!std::filesystem::is_regular_file(project::source_file(*work.project(), {project::Root::content, m.to}))) continue; // references taken back alone
            if (auto path = core::VirtualPath::parse("ROUTES/" + work.project()->id + "/" + m.to)) awaited_.push_back(std::move(*path));
        }
        held_since_ = seconds_now();
        held_builds_ = work.builds();
        frame_.world->hold(true);
    }
    work.build();
    if (!plan.files.empty()) shown_ = plan.files.front().to;
    ++version_;
}

bool AssetMoves::apply(const Request& request, const project::MovePlan& shown, std::string& error, std::optional<project::MovePlan>* now) {
    if (error = why_busy(); !error.empty()) return false;
    const auto project = *frame_.work->project();
    // Worked out again: what changed since it was shown is in it.
    auto how = options();
    const auto known = frame_.links ? frame_.links->links() : nullptr;
    how.known = known.get();
    how.files_there = request.files_there;
    auto plan = project::plan_move(project, request.moves, how);
    if (!plan.ok()) {
        error = plan.error;
        return false;
    }
    if (!same_change(plan, shown)) {
        error = tr("the project's files changed meanwhile: look at the changes again");
        if (now) *now = std::move(plan);
        return false;
    }
    if (!project::apply_move(project, plan, error)) return false;
    // As it was asked: a folder by its own name, several by the first.
    const auto from = request.moves.front().from, to = request.moves.front().to;
    const auto others = request.moves.size() > 1 ? " " + trf("and %zu more", request.moves.size() - 1) : std::string();
    const auto told = plan.files_there ? trf("references led to %s: %zu in %zu files", (to + others).c_str(), references_of(plan), plan.changes.size())
                                      : trf("moved: %s to %s, references rewritten: %zu in %zu files", (from + others).c_str(), to.c_str(), references_of(plan), plan.changes.size());
    auto step = std::make_shared<Step>();
    step->root = project.root;
    step->done = std::move(plan);
    step->asked = request.moves;
    for (auto& m : step->asked)
        for (auto* name : {&m.from, &m.to}) {
            std::replace(name->begin(), name->end(), '\\', '/');
            while (name->ends_with('/')) name->pop_back();
        }
    carry(*step, nullptr);
    after(*step);
    frame_.work->say(told);
    rest(*step);
    // A move of many files does not push the edits before it off the list.
    std::size_t bytes = 0;
    const auto places_bytes = [](const std::vector<project::NamePlace>& places) {
        std::size_t n = 0;
        for (const auto& p : places) n += sizeof p + p.what.size() + p.was.size() + p.now.size();
        return n;
    };
    for (const auto& m : step->done.files) bytes += sizeof m + m.from.size() + m.to.size();
    for (const auto& c : step->done.changes) bytes += sizeof c + places_bytes(c.places) + (c.held ? places_bytes(*c.held) : 0);
    if (frame_.world)
        frame_.world->undo().push({.name = trf(step->done.files_there ? "the references to %s" : "the move of %s", (from + others).c_str()),
                                   .bytes = bytes,
                                   .try_undo = [this, step] { return take_back(*step); },
                                   .try_redo = [this, step] { return take_back(*step); }});
    return true;
}

// The step undone, or done again: the way back from where it is.
bool AssetMoves::take_back(Step& step) {
    std::string error = why_busy();
    // A build under way does not hinder it: a file held is waited for.
    if (frame_.work && frame_.work->building()) error.clear();
    if (error.empty() && frame_.work->project()->root != step.root) error = tr("it was in another project");
    if (error.empty()) {
        const auto project = *frame_.work->project();
        auto done = step.done;
        step.texts.give(done);
        auto back = project::plan_back(project, done);
        if (!back.ok()) {
            error = back.error;
        } else if (project::apply_move(project, back, error)) {
            const auto undone = std::exchange(step.done, std::move(back));
            for (auto& m : step.asked) std::swap(m.from, m.to);
            carry(step, &undone);
            after(step);
            // Changed since so that nobody knows whose the names are.
            std::set<std::string> doubtful(step.done.unread.begin(), step.done.unread.end());
            for (const auto& l : step.done.left) doubtful.insert(project::shown_name(l.file));
            for (const auto& file : doubtful) frame_.work->say(trf("the move is taken back, but the references in this file are not: %s", file.c_str()));
            rest(step);
            return true;
        }
    }
    if (frame_.work) frame_.work->say(trf("the move is not taken back, nothing was changed: %s", error.c_str()));
    return false;
}

// ---- The dialog -------------------------------------------------------------

void AssetMoves::ask(const std::string& path, const bool folder) {
    dialog_ = {.path = path, .folder = folder, .open = true, .begin = true, .mark_name = true, .text = path};
}

namespace {

// A dialog's line over its buttons, on as many lines as it takes; the room
// it and they need under the list.
struct FootNote {
    std::string text;
    std::optional<ImVec4> colour; // none: a quiet one
    [[nodiscard]] float room() const {
        const float wrap = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        // The buttons under it are ui::look::dialog_buttons' (a little gap first).
        return ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap).y + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y * 4.0f;
    }
    void draw() const {
        ImGui::PushStyleColor(ImGuiCol_Text, colour ? *colour : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }
};

// The button pressed: the window waits for the move, so what it does is
// shown first, in a frame that is seen.
constexpr int frames_told = 3;
FootNote foot_note(const std::string& error, const std::string& busy, const int moving) {
    if (moving > 0) return {tr("Moving..."), yellow};
    if (!error.empty()) return {error, red};
    if (!busy.empty()) return {busy, yellow};
    return {tr("Nothing is written till the button is pressed. Undo: Ctrl+Z."), std::nullopt};
}

} // namespace

void AssetMoves::preview_ui(const Preview& preview) {
    const auto& plan = preview.plan;
    constexpr std::size_t most = 200;
    const auto more = [&](const std::size_t n) {
        if (n > most) ImGui::TextDisabled("%s", trf("and %zu more", n - most).c_str());
    };
    if (!plan.files_there && ImGui::CollapsingHeader((trf("Files that go: %zu", plan.files.size()) + "###move_files").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (std::size_t i = 0; i < plan.files.size() && i < most; ++i)
            ImGui::TextUnformatted((plan.files[i].from + "  ->  " + plan.files[i].to).c_str());
        more(plan.files.size());
    }
    if (ImGui::CollapsingHeader((trf("References rewritten: %zu, in files: %zu", references_of(plan), plan.changes.size()) + "###move_changes").c_str(),
                                ImGuiTreeNodeFlags_DefaultOpen)) {
        if (plan.changes.empty() && preview.unsaved.empty()) ImGui::TextDisabled("%s", tr("No openRTS file refers to it."));
        for (std::size_t i = 0; i < plan.changes.size() && i < most; ++i) {
            const auto& c = plan.changes[i];
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::TreeNode("##change", "%s: %zu", project::shown_name(c.file).c_str(), c.references)) {
                for (const auto& [before, after] : c.names) ImGui::TextUnformatted((before + "  ->  " + after).c_str());
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        more(plan.changes.size());
        for (const auto& [file, n] : preview.unsaved) ImGui::TextUnformatted(trf("%s, not saved in the editor: %zu", file.c_str(), n).c_str());
    }
    if (!plan.left.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, yellow);
        const bool shown = ImGui::CollapsingHeader((trf("MSTS and FBX files are not changed, references that will lose it: %zu", plan.left.size()) + "###move_left").c_str(),
                                                   ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::PopStyleColor();
        if (shown) {
            for (std::size_t i = 0; i < plan.left.size() && i < most; ++i) {
                const auto& l = plan.left[i];
                std::string text = project::shown_name(l.file) + ": " + l.text;
                if (l.line > 0) text += ", " + trf("line %d", l.line);
                if (!l.leads_after.empty()) text += ", " + trf("it will take %s", l.leads_after.c_str());
                ImGui::TextUnformatted(text.c_str());
            }
            more(plan.left.size());
        }
    }
    for (std::size_t i = 0; i < plan.warnings.size() && i < most; ++i) ImGui::TextColored(yellow, "%s", plan.warnings[i].c_str());
    more(plan.warnings.size());
    if (!plan.unread.empty() && ImGui::CollapsingHeader((trf("Files that do not read, their references are not known: %zu", plan.unread.size()) + "###move_unread").c_str())) {
        for (std::size_t i = 0; i < plan.unread.size() && i < most; ++i) ImGui::TextUnformatted(plan.unread[i].c_str());
        more(plan.unread.size());
    }
}

void AssetMoves::draw() {
    draw_offers();
    auto& d = dialog_;
    if (!d.open) return;
    const std::string title = std::string(tr("Rename or move")) + "###asset_move";
    if (std::exchange(d.begin, false)) ImGui::OpenPopup(title.c_str());
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(720.0f, viewport->WorkSize.x * 0.9f), std::min(480.0f, viewport->WorkSize.y * 0.9f)}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str(), &d.open)) return;
    ImGui::TextWrapped("%s", trf(d.folder ? "Folder: %s" : "File: %s", d.path.c_str()).c_str());
    ImGui::TextUnformatted(d.folder ? tr("Its new path in Content") : tr("Its new path in Content, with the name"));
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    if (path_field("##move_to", d.text, d.mark_name)) {
        d.typed_at = seconds_now();
        d.error.clear();
    }
    // Worked out while it is typed, once the typing rests.
    if (d.text != d.asked && seconds_now() - d.typed_at > 0.3) {
        d.asked = d.text;
        d.preview.reset();
        d.request = {.moves = {{d.path, d.text}}};
        if (d.text != d.path)
            plan(d.request, [this, text = d.text, path = d.path](Preview preview) {
                if (dialog_.open && dialog_.asked == text && dialog_.path == path) dialog_.preview = std::move(preview);
            });
    }
    const bool current = d.preview && d.asked == d.text;
    const auto busy = why_busy();
    const auto note = foot_note(d.error, busy, d.moving);
    if (ImGui::BeginChild("##move_changes", {0.0f, -note.room()}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        if (d.text == d.path) ImGui::TextDisabled("%s", tr("Type the new path: what changes is listed here."));
        else if (!current) ImGui::TextDisabled("%s", tr("Reading the project's files..."));
        else if (!d.preview->plan.ok()) ImGui::TextColored(red, "%s", d.preview->plan.error.c_str());
        else preview_ui(*d.preview);
    }
    ImGui::EndChild();
    note.draw();
    const bool ready = current && d.preview->plan.ok() && busy.empty();
    const auto choice = ui::look::dialog_buttons(tr("Move the files"), tr("Cancel"), ready && d.moving == 0);
    if (choice == ui::look::DialogChoice::ok) d.moving = frames_told;
    else if (d.moving > 0 && --d.moving == 0 && ready) {
        std::optional<project::MovePlan> now;
        if (apply(d.request, d.preview->plan, d.error, &now)) d.open = false;
        else if (now) d.preview = with_unsaved(std::move(*now));
    }
    if (choice == ui::look::DialogChoice::cancel) d.open = false;
    if (!d.open) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void AssetMoves::draw_offers() {
    if (!offers_open_) return;
    const std::string title = std::string(tr("Files moved outside the editor")) + "###asset_offers";
    if (std::exchange(offers_begin_, false)) {
        ImGui::OpenPopup(title.c_str());
        offers_error_.clear();
        offers_moving_ = 0;
    }
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(760.0f, viewport->WorkSize.x * 0.9f), std::min(520.0f, viewport->WorkSize.y * 0.9f)}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str(), &offers_open_)) return;
    ImGui::TextWrapped("%s", tr("These files are gone, and the same ones are in another place. Where should the references lead?"));
    const float rest = ImGui::GetContentRegionAvail().y;
    if (ImGui::BeginChild("##offers", {0.0f, rest * 0.4f}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        // A line for each file, for each place it may be in and for none of
        // them (-2, 0.., -1); those in sight are drawn.
        std::vector<std::pair<std::size_t, int>> lines;
        for (std::size_t i = 0; i < offers_.size(); ++i) {
            lines.emplace_back(i, -2);
            for (std::size_t k = 0; k < offers_[i].to.size(); ++k) lines.emplace_back(i, static_cast<int>(k));
            lines.emplace_back(i, -1);
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(lines.size()), ImGui::GetFrameHeightWithSpacing());
        while (clipper.Step())
            for (int l = clipper.DisplayStart; l < clipper.DisplayEnd; ++l) {
                const auto [i, k] = lines[static_cast<std::size_t>(l)];
                auto& o = offers_[i];
                ImGui::PushID(l);
                if (k == -2) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted((o.from + ": " + trf("references %zu", o.references)).c_str());
                } else {
                    ImGui::Indent();
                    if (ImGui::RadioButton(k < 0 ? tr("Leave as it is") : o.to[static_cast<std::size_t>(k)].c_str(), o.chosen == k)) o.chosen = k;
                    ImGui::Unindent();
                }
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    Request request{.files_there = true};
    for (const auto& o : offers_)
        if (o.chosen >= 0) request.moves.push_back({o.from, o.to[static_cast<std::size_t>(o.chosen)]});
    if (request != offers_request_) {
        offers_request_ = request;
        offers_preview_.reset();
        if (!request.moves.empty())
            plan(request, [this, request](Preview preview) {
                if (offers_request_ == request) offers_preview_ = std::move(preview);
            });
    }
    const auto busy = why_busy();
    const auto note = foot_note(offers_error_, busy, offers_moving_);
    if (ImGui::BeginChild("##offers_changes", {0.0f, -note.room()}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        if (request.moves.empty()) ImGui::TextDisabled("%s", tr("Choose a file: what changes is listed here."));
        else if (!offers_preview_) ImGui::TextDisabled("%s", tr("Reading the project's files..."));
        else if (!offers_preview_->plan.ok()) ImGui::TextColored(red, "%s", offers_preview_->plan.error.c_str());
        else preview_ui(*offers_preview_);
    }
    ImGui::EndChild();
    note.draw();
    const bool ready = offers_preview_ && offers_preview_->plan.ok() && busy.empty();
    const auto choice = ui::look::dialog_buttons(tr("Fix the references"), tr("Close"), ready && offers_moving_ == 0, true,
                                                 busy.empty() ? tr("Do not offer these again") : nullptr);
    if (choice == ui::look::DialogChoice::ok) offers_moving_ = frames_told;
    else if (offers_moving_ > 0 && --offers_moving_ == 0 && ready) {
        std::optional<project::MovePlan> now;
        if (apply(offers_request_, offers_preview_->plan, offers_error_, &now)) offers_open_ = false;
        else if (now) offers_preview_ = with_unsaved(std::move(*now));
    }
    if (choice == ui::look::DialogChoice::other) {
        std::vector<std::string> files;
        for (const auto& o : offers_) files.push_back(o.from);
        if (frame_.work->forget_moved(files)) offers_open_ = false;
    }
    if (choice == ui::look::DialogChoice::cancel) offers_open_ = false;
    if (!offers_open_) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// ---- MCP ----------------------------------------------------------------------

namespace {

json5::Value text_value(std::string text) { return mcp::string_value(std::move(text)); }
json5::Value count_value(const std::size_t n) { return mcp::number_value(static_cast<double>(n)); }

json5::Value names_value(const std::vector<std::string>& names) {
    std::vector<json5::Value> items;
    for (const auto& n : names) items.push_back(text_value(n));
    return mcp::array_value(std::move(items));
}

} // namespace

json5::Value AssetMoves::json_of(const Preview& preview) {
    constexpr std::size_t most = 200;
    const auto& plan = preview.plan;
    std::vector<json5::Value> files, changes, left, unsaved;
    for (std::size_t i = 0; i < plan.files.size() && i < most; ++i)
        files.push_back(mcp::object_value({{"from", text_value(plan.files[i].from)}, {"to", text_value(plan.files[i].to)}}));
    for (std::size_t i = 0; i < plan.changes.size() && i < most; ++i) {
        std::vector<json5::Value> names;
        for (const auto& [before, after] : plan.changes[i].names)
            names.push_back(mcp::object_value({{"was", text_value(before)}, {"becomes", text_value(after)}}));
        changes.push_back(mcp::object_value({{"file", text_value(project::shown_name(plan.changes[i].file))},
                                             {"references", count_value(plan.changes[i].references)},
                                             {"names", mcp::array_value(std::move(names))}}));
    }
    for (std::size_t i = 0; i < plan.left.size() && i < most; ++i)
        left.push_back(mcp::object_value({{"file", text_value(project::shown_name(plan.left[i].file))},
                                          {"line", count_value(static_cast<std::size_t>(std::max(plan.left[i].line, 0)))},
                                          {"written", text_value(plan.left[i].text)},
                                          {"leads_now", text_value(plan.left[i].leads_now)},
                                          {"leads_after", text_value(plan.left[i].leads_after)}}));
    for (const auto& [file, n] : preview.unsaved) unsaved.push_back(mcp::object_value({{"file", text_value(file)}, {"references", count_value(n)}}));
    return mcp::object_value({{"files", count_value(plan.files.size())},
                              {"moves", mcp::array_value(std::move(files))},
                              {"references_rewritten", count_value(references_of(plan))},
                              {"files_rewritten", count_value(plan.changes.size())},
                              {"rewritten", mcp::array_value(std::move(changes))},
                              {"unsaved", mcp::array_value(std::move(unsaved))},
                              {"left_count", count_value(plan.left.size())},
                              {"left", mcp::array_value(std::move(left))},
                              {"warnings", names_value(plan.warnings)},
                              {"unread", names_value(plan.unread)}});
}

void AssetMoves::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "asset_move",
        .title = "Move or rename a file",
        .description = "Moves or renames a file or a whole folder of the open project's Content and rewrites every reference to it in "
                       "openRTS's files (docs/editor.md, \"Moving assets\"): one step of the undo (objects_history undo takes it back byte for "
                       "byte). What belongs to it by its name goes along (a shape's .sd, an OBJ's .mtl, a model's .openrts and material, an "
                       "image's material and seasons' variants). from, to: paths in Content (\"SHAPES/box.s\"). Without apply nothing is "
                       "changed: the answer lists the files that go, the references rewritten, and left: references of the MSTS files (.w, "
                       ".s, .trk ...) and of FBX, never changed, which will lose the file. apply true does it. dialog true opens the "
                       "editor's window with it for the person to look at and decide.",
        .input_schema = object_schema({{"from", typed_schema("string", "The file or folder in Content.")},
                                       {"to", typed_schema("string", "Its new path in Content, with its name.")},
                                       {"apply", typed_schema("boolean", "Do it (default false: only what would change).")},
                                       {"dialog", typed_schema("boolean", "Show it to the person instead (default false).")}},
                                      {"from", "to"}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto text = [&](const char* name) {
                    const auto* v = args.find(name);
                    return v && v->is_string() ? v->string : std::string();
                };
                const auto flag = [&](const char* name) {
                    const auto* v = args.find(name);
                    return v && v->is_boolean() && v->boolean;
                };
                const auto from = text("from"), to = text("to");
                if (from.empty() || to.empty()) return reply(mcp::text_result("from and to: paths in Content", true));
                if (!frame_.work || !frame_.work->project()) return reply(mcp::text_result("no project is open (File > Open project)", true));
                if (flag("dialog")) {
                    const auto place = project::source_file(*frame_.work->project(), {project::Root::content, from});
                    std::error_code ec;
                    ask(from, std::filesystem::is_directory(place, ec));
                    dialog_.text = to;
                    return reply(mcp::text_result("the window \"Rename or move\" is open: the person decides"));
                }
                const Request request{.moves = {{from, to}}};
                plan(request, [this, reply, request, apply_it = flag("apply")](Preview preview) {
                    if (!preview.plan.ok()) return reply(mcp::text_result(preview.plan.error, true));
                    auto answer = json_of(preview);
                    std::string error;
                    const bool done = apply_it && apply(request, preview.plan, error);
                    mcp::set_member(answer, "applied", mcp::boolean_value(done));
                    if (!error.empty()) mcp::set_member(answer, "error", text_value(error));
                    reply(mcp::text_result(json5::write(answer, {.strict = true}), !error.empty()));
                });
            },
    });
    endpoint.add_tool({
        .name = "assets_moved_outside",
        .title = "Files moved outside the editor",
        .description = "The files of the open project moved or renamed in Explorer (docs/editor.md, \"Moving assets\"): the build knows "
                       "them by their bytes, references still name the old place. Without arguments lists them: from, to (the files with the same "
                       "bytes; several: the person has to say which), references. fix: the ones to lead, each {from, to}; with "
                       "apply true the references are rewritten in one step of the undo, without it the answer is what would change. "
                       "dialog true opens the editor's window for the person to decide.",
        .input_schema = object_schema({{"fix", typed_schema("array", "Which references to lead where: [{from, to}].")},
                                       {"apply", typed_schema("boolean", "Do it (default false: only what would change).")},
                                       {"dialog", typed_schema("boolean", "Show them to the person (default false).")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto flag = [&](const char* name) {
                    const auto* v = args.find(name);
                    return v && v->is_boolean() && v->boolean;
                };
                if (flag("dialog")) {
                    show_offers();
                    return reply(offers_.empty() ? mcp::text_result("no such files", true) : mcp::text_result("the window is open: the person decides"));
                }
                const auto* fix = args.find("fix");
                if (!fix || !fix->is_array() || fix->items.empty()) {
                    std::vector<json5::Value> list;
                    for (const auto& o : offers_)
                        list.push_back(mcp::object_value({{"from", text_value(o.from)},
                                                          {"to", names_value(o.to)},
                                                          {"references", count_value(o.references)},
                                                          {"left", count_value(o.left)}}));
                    return reply(mcp::text_result(json5::write(mcp::object_value({{"moved", mcp::array_value(std::move(list))}}), {.strict = true})));
                }
                Request request{.files_there = true};
                for (const auto& item : fix->items) {
                    const auto* from = item.is_object() ? item.find("from") : nullptr;
                    const auto* to = item.is_object() ? item.find("to") : nullptr;
                    if (!from || !to || !from->is_string() || !to->is_string()) return reply(mcp::text_result("fix: each {from, to}", true));
                    request.moves.push_back({from->string, to->string});
                }
                plan(request, [this, reply, request, apply_it = flag("apply")](Preview preview) {
                    if (!preview.plan.ok()) return reply(mcp::text_result(preview.plan.error, true));
                    auto answer = json_of(preview);
                    std::string error;
                    const bool done = apply_it && apply(request, preview.plan, error);
                    mcp::set_member(answer, "applied", mcp::boolean_value(done));
                    if (!error.empty()) mcp::set_member(answer, "error", text_value(error));
                    reply(mcp::text_result(json5::write(answer, {.strict = true}), !error.empty()));
                });
            },
    });
}

} // namespace openrts::editor
