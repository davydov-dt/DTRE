// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "asset_import.hpp"

#include <openrts/assets/model_loader.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/json5_edit.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include "material_library.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iterator>
#include <span>
#include <string_view>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace look = ui::look;
using ui::tr;
using ui::trf;

namespace {

constexpr const char* window_id = "###editor_import";
constexpr const char* question_id = "###import_taken";
constexpr const char* settings_suffix = ".import.json5";
constexpr std::size_t read_at_once = 3;

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}
// "": no path (not UTF-8).
fs::path from_utf8(const std::string_view text) {
    try {
        return fs::path(std::u8string(text.begin(), text.end()));
    } catch (const std::exception&) {
        return {};
    }
}
fs::path settings_of(const fs::path& model) {
    auto out = model;
    out += settings_suffix;
    return out;
}
fs::file_time_type time_of(const fs::path& file) {
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    return ec ? fs::file_time_type{} : time;
}
bool there(const fs::path& file) {
    std::error_code ec;
    return !file.empty() && fs::is_regular_file(file, ec);
}

template <class T>
bool ready(const std::future<T>& made) {
    return made.valid() && made.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

struct Unit {
    const char* name; // of the settings
    float metres;
};
constexpr Unit units[] = {{"m", 1.0f}, {"cm", 0.01f}, {"mm", 0.001f}, {"in", 0.0254f}, {"ft", 0.3048f}};
const Unit* unit_of(const float metres) {
    for (const auto& unit : units)
        if (std::abs(unit.metres - metres) < unit.metres * 1e-3f) return &unit;
    return nullptr;
}
std::string unit_words(const float metres) {
    const auto* unit = unit_of(metres);
    const std::string_view name = unit ? unit->name : "";
    if (name == "m") return tr("metres");
    if (name == "cm") return tr("centimetres");
    if (name == "mm") return tr("millimetres");
    if (name == "in") return tr("inches");
    if (name == "ft") return tr("feet");
    char number[32];
    std::snprintf(number, sizeof number, "%g", static_cast<double>(metres));
    return trf("one unit is %s m", number);
}

} // namespace

AssetImport::~AssetImport() {
    for (auto* list : {&batches_, &stopped_})
        for (auto& batch : *list) batch.progress->cancel = true;
    for (auto* list : {&batches_, &stopped_})
        for (auto& batch : *list) {
            if (batch.reading.valid()) batch.reading.wait();
            if (batch.copying.valid()) batch.copying.wait();
        }
    for (auto& card : cards_)
        if (card.reading.valid()) card.reading.wait();
    for (auto& reading : left_) reading.wait();
}

fs::path AssetImport::models_folder() const {
    const auto& project = *frame_.work->project();
    const auto it = project.drop_folders.find("models");
    return (project.root / from_utf8(it != project.drop_folders.end() ? it->second : "Content/Models")).lexically_normal();
}

std::optional<RoutePose> AssetImport::under(const float x, const float y) const {
    if (!frame_.world || !frame_.world->active() || !frame_.bridge->ground_under) return std::nullopt;
    const auto hit = frame_.bridge->ground_under(x, y);
    if (!hit) return std::nullopt;
    return RoutePose{.tile_x = hit->place.tile_x, .tile_z = hit->place.tile_z, .position = {hit->place.x, hit->place.y, hit->place.z}};
}

// ---- The files on their way -------------------------------------------------

void AssetImport::update(const ImportFrame& frame) {
    frame_ = frame;
    const auto& project = frame.work->project();
    const auto folder = project ? core::path_text(project->root) : std::string();
    if (folder != project_) {
        project_ = folder;
        stop_all("the project was closed");
        drop_cards();
        placing_.clear();
        error_.clear();
        imported_.clear();
        open_ = false;
    }
    sweep();
    if (!project) {
        dropped_.clear();
        return;
    }
    if (!dropped_.empty()) {
        // The mouse is where they were let go now.
        Batch batch{.files = std::exchange(dropped_, {})};
        const auto* over = ImGui::GetCurrentContext()->HoveredWindow;
        const std::string_view window = over ? std::string_view(over->Name) : std::string_view();
        if (window.find("###editor_edit") != std::string_view::npos) {
            const auto view = ui::game_view();
            const auto mouse = ImGui::GetIO().MousePos;
            const float x = (mouse.x - view.pos.x) / (std::max)(view.size.x, 1.0f), y = (mouse.y - view.pos.y) / (std::max)(view.size.y, 1.0f);
            if (x >= 0.0f && y >= 0.0f && x <= 1.0f && y <= 1.0f) batch.place = under(x, y);
        } else if (window.find("###editor_assets") != std::string_view::npos && !frame.assets_folder.empty()) {
            batch.folder = content_path(project->content(), frame.assets_folder);
        }
        if (!frame.take || !frame.take(window, batch.files)) bring(std::move(batch));
    }
    step();
    put_on_map();
    read_cards();
}

void AssetImport::drop(std::vector<fs::path> files) {
    if (!frame_.work || !frame_.work->project()) {
        if (frame_.work) frame_.work->drop(files, {}); // it says so
        return;
    }
    dropped_.insert(dropped_.end(), std::make_move_iterator(files.begin()), std::make_move_iterator(files.end()));
}

void AssetImport::choose_files() {
    if (!frame_.work || !frame_.work->project() || !frame_.bridge || !frame_.bridge->open_files) return;
    auto files = frame_.bridge->open_files(tr("Models, images, sounds"), "*.fbx;*.obj;*.gltf;*.glb;*.s;*.ace;*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.dds;*.wav;*.ogg");
    if (!files.empty()) bring({.files = std::move(files)});
}

void AssetImport::bring(Batch batch) {
    if (batches_.empty()) {
        drop_cards();
        error_.clear();
    }
    // Something to show at once: a model takes a while.
    std::error_code ec;
    std::size_t more = 0;
    for (const auto& file : batch.files) {
        if (!foreign_model(file) && !fs::is_directory(file, ec)) continue;
        if (batch.names.size() < 60) batch.names += (batch.names.empty() ? "" : ", ") + utf8(file.filename());
        else ++more;
    }
    if (more > 0) batch.names += ", ...";
    if (!batch.names.empty()) open_ = appear_ = true;
    batches_.push_back(std::move(batch));
}

// The batches' workers told to stop: they end by themselves.
void AssetImport::stop_all(const char* why) {
    for (auto& batch : batches_) {
        batch.progress->cancel = true;
        if (batch.reply) std::exchange(batch.reply, nullptr)(mcp::text_result(why, true));
        if (batch.reading.valid() || batch.copying.valid()) stopped_.push_back(std::move(batch));
    }
    batches_.clear();
}

void AssetImport::drop_cards() {
    for (auto& card : cards_)
        if (card.reading.valid()) left_.push_back(std::move(card.reading));
    cards_.clear();
    chosen_ = 0;
}

// What was put in after all when it was stopped is taken out again.
void AssetImport::sweep() {
    std::erase_if(left_, [](const auto& reading) { return ready(reading); });
    for (auto it = stopped_.begin(); it != stopped_.end();) {
        if ((it->reading.valid() && !ready(it->reading)) || (it->copying.valid() && !ready(it->copying))) {
            ++it;
            continue;
        }
        if (it->copying.valid()) {
            auto copied = it->copying.get();
            std::string error;
            std::error_code ec;
            if (copied.placed && take_out(*copied.placed, error)) fs::remove_all(copied.placed->keep, ec);
            if (!error.empty()) error_ = error, open_ = true;
        }
        it = stopped_.erase(it);
    }
}

void AssetImport::step() {
    if (batches_.empty()) return;
    auto& batch = batches_.front();
    if (!batch.read && !batch.copying.valid()) {
        if (!batch.reading.valid()) {
            batch.reading = std::async(std::launch::async, [files = batch.files, folder = target(batch), progress = batch.progress] {
                Batch::Read read;
                try {
                    read.plan = plan_import(files, progress.get());
                    if (!progress->cancel)
                        for (const auto& group : read.plan.groups) read.taken.push_back(taken_names(group, folder));
                } catch (const std::exception&) {
                    read = {}; // no memory for it, a name that is no text
                }
                return read;
            });
            return;
        }
        if (!ready(batch.reading)) return;
        batch.read = batch.reading.get();
        auto& plan = batch.read->plan;
        batch.read->taken.resize(plan.groups.size());
        const auto& project = *frame_.work->project();
        // One from inside the project stays where it is: its card only.
        std::error_code ec;
        const auto content = fs::weakly_canonical(project.content(), ec);
        for (std::size_t i = plan.groups.size(); i-- > 0;) {
            auto& group = plan.groups[i];
            const auto relative = fs::weakly_canonical(group.source, ec).lexically_relative(content);
            if (relative.empty() || *relative.begin() == "..") continue;
            for (auto& each : group.models) {
                auto source = each.model.failure ? std::string() : utf8(fs::is_directory(group.source, ec) ? relative / from_utf8(each.to) : relative);
                (void)add_card(std::move(source), std::move(each.model), {});
            }
            plan.groups.erase(plan.groups.begin() + static_cast<std::ptrdiff_t>(i));
            batch.read->taken.erase(batch.read->taken.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (batch.reply && plan.groups.empty() && !plan.rest.empty()) {
            std::exchange(batch.reply, nullptr)(mcp::text_result("no glTF, OBJ or FBX model in these files", true));
            batches_.pop_front();
            return;
        }
        for (const auto& [kind, files] : plan.rest) {
            if (batch.reply) break; // (its question about a name taken would wait for a person)
            const auto to = project.drop_folders.find(kind);
            frame_.work->drop(files, !batch.folder.empty() ? batch.folder : to != project.drop_folders.end() ? project.root / from_utf8(to->second) : fs::path());
        }
    }
    if (!batch.copying.valid()) {
        const bool taken = std::any_of(batch.read->taken.begin(), batch.read->taken.end(), [](const auto& names) { return !names.empty(); });
        if (!taken || batch.answer) begin_copying(batch); // (else asked: draw())
        return;
    }
    if (!ready(batch.copying)) return;
    finish(batch);
    batches_.pop_front();
}

void AssetImport::begin_copying(Batch& batch) {
    const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto keep = frame_.work->project()->root / "Library" / "Undo" / (std::to_string(stamp) + "-" + std::to_string(++serial_));
    batch.progress->done = 0;
    batch.progress->total = 0;
    batch.copying = std::async(std::launch::async, [read = std::move(*batch.read), answer = batch.answer.value_or(Clash::replace), folder = target(batch), keep,
                                                    progress = batch.progress]() mutable {
        Batch::Copied out;
        try {
            // What earlier runs' steps kept, a week on.
            std::error_code ec;
            for (const auto& old : fs::directory_iterator(keep.parent_path(), ec)) {
                std::error_code unread;
                if (const auto time = fs::last_write_time(old.path(), unread); !unread && fs::file_time_type::clock::now() - time > std::chrono::hours(24 * 7))
                    fs::remove_all(old.path(), unread);
            }
            std::vector<FileToCopy> files;
            for (std::size_t i = 0; i < read.plan.groups.size(); ++i) {
                auto& group = read.plan.groups[i];
                if (!read.taken[i].empty()) {
                    if (answer == Clash::skip) continue;
                    if (answer == Clash::keep_both) renumber(group, folder);
                }
                for (auto file : group.files) {
                    if (!group.folder.empty()) file.to = group.folder + "/" + file.to;
                    files.push_back(std::move(file));
                }
                // One of the name was there with its own settings: made by them.
                for (auto& each : group.models) {
                    if (each.model.failure || each.model.own_settings) continue;
                    std::string error;
                    if (const auto text = read_text(settings_of(folder / from_utf8(group.folder) / from_utf8(each.to))))
                        if (const auto settings = project::parse_import_settings(*text, error)) each.model = read_model(fs::path(each.model.file), false, settings);
                }
                out.groups.push_back(std::move(group));
            }
            out.placed = put_files(files, folder, keep, out.error, progress.get());
            if (out.placed && out.placed->files.empty()) fs::remove_all(keep, ec);
        } catch (const std::exception& e) {
            out.placed.reset();
            out.error = e.what();
        }
        return out;
    });
    batch.read.reset();
}

void AssetImport::finish(Batch& batch) {
    auto copied = batch.copying.get();
    const auto& project = *frame_.work->project();
    if (!copied.placed) {
        error_ = copied.error;
        open_ = appear_ = true;
        if (batch.reply) std::exchange(batch.reply, nullptr)(mcp::text_result(copied.error, true));
        return;
    }
    const auto folder = target(batch);
    std::vector<std::string> names, sources;
    std::vector<mcp::json5::Value> described;
    const auto before = cards_.size();
    for (auto& group : copied.groups)
        for (auto& each : group.models) {
            std::string source;
            if (!each.model.failure) {
                const auto place = (folder / from_utf8(group.folder) / from_utf8(each.to)).lexically_normal();
                source = utf8(place.lexically_relative(project.content()));
                sources.push_back(source);
                names.push_back(utf8(place.filename()));
                each.model.file = place;
            }
            auto& card = add_card(source, std::move(each.model), std::move(each.left));
            described.push_back(describe(card));
        }
    if (cards_.size() > before) {
        open_ = true;
        // The first that is taken in front.
        chosen_ = before;
        for (std::size_t i = before; i < cards_.size(); ++i)
            if (!cards_[i].source.empty()) {
                chosen_ = i;
                break;
            }
    }
    const auto files = copied.placed->files.size();
    if (files > 0) {
        std::vector<project::Source> changed;
        for (const auto& file : copied.placed->files)
            if (auto source = utf8(file.lexically_relative(project.content())); !source.ends_with(settings_suffix)) changed.push_back({project::Root::content, std::move(source)});
        for (const auto& source : sources) changed.push_back({project::Root::content, source});
        const auto name = names.size() == 1 ? trf("Import %s", names.front().c_str()) : trf("Import models: %zu", names.size());
        const auto placed = std::make_shared<PlacedFiles>(std::move(*copied.placed));
        const auto swap = [this, placed](const bool out) {
            std::string error;
            if (out ? take_out(*placed, error) : put_back(*placed, error)) return;
            error_ = error;
            open_ = appear_ = true;
        };
        if (frame_.world)
            frame_.world->undo().push({.name = (batch.reply ? "MCP: " : "") + name, .undo = [swap] { swap(true); }, .redo = [swap] { swap(false); }, .bytes = files * 256});
        frame_.work->build(std::move(changed));
    }
    if (!sources.empty()) imported_ = sources.front();
    if (batch.place && sources.size() == 1) placing_.push_back({sources.front(), *batch.place, std::chrono::steady_clock::now() + std::chrono::minutes(5)});
    if (batch.reply)
        std::exchange(batch.reply, nullptr)(mcp::text_result(
            core::json5::write(mcp::object_value({{"models", mcp::array_value(std::move(described))}, {"files_copied", mcp::number_value(static_cast<double>(files))}}),
                               {.strict = true})));
}

// The model let go over the Edit picture: put there once the route has it.
void AssetImport::put_on_map() {
    if (placing_.empty() || !frame_.world || !frame_.world->active() || frame_.world->stepping() || !frame_.bridge->vfs) return;
    auto& next = placing_.front();
    const auto state = frame_.work->source(next.source);
    const bool settled = !frame_.work->building() && state.known && !state.stale;
    const bool failed = settled && state.state == project::SourceState::State::failed;
    const auto vfs = frame_.bridge->vfs();
    const auto path = core::VirtualPath::parse("ROUTES/" + frame_.work->project()->id + "/" + next.source);
    if (settled && !failed && vfs && path && assets::exists(*vfs, *path)) {
        std::string error;
        if (const auto made = frame_.world->create_model(next.source, next.at, source_file(next.source), error)) frame_.world->choose(std::span(&*made, 1));
        else error_ = error, open_ = true;
        placing_.erase(placing_.begin());
    } else if (failed || std::chrono::steady_clock::now() > next.until || !there(content_path(frame_.work->project()->content(), next.source))) {
        placing_.erase(placing_.begin());
    }
}

// The one question: what to do with the names taken.
void AssetImport::ask(Batch& batch) {
    if (!ImGui::IsPopupOpen(question_id)) ImGui::OpenPopup(question_id);
    const std::string title = std::string(tr("The name is taken")) + question_id;
    if (!look::begin_dialog(title.c_str(), 480.0f)) return;
    look::hint(tr("In the project already, and different:"));
    ImGui::PushTextWrapPos(0.0f);
    std::size_t shown = 0, all = 0;
    const auto& groups = batch.read->plan.groups;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (batch.read->taken[i].empty() || ++all > 8) continue;
        ++shown;
        ImGui::TextUnformatted(look::glyph(groups[i].folder.empty() ? look::Icon::cube : look::Icon::folder));
        ImGui::SameLine();
        ImGui::TextUnformatted((!groups[i].folder.empty() ? groups[i].folder : groups[i].models.front().to).c_str());
    }
    if (all > shown) look::hint(trf("and %zu more", all - shown).c_str());
    ImGui::PopTextWrapPos();
    switch (look::dialog_buttons(tr("Keep both (a number added)"), tr("Skip"), true, true, tr("Replace"))) {
    case look::DialogChoice::ok: batch.answer = Clash::keep_both; break;
    case look::DialogChoice::other: batch.answer = Clash::replace; break;
    case look::DialogChoice::cancel: batch.answer = Clash::skip; break;
    case look::DialogChoice::none: break;
    }
    if (batch.answer) ImGui::CloseCurrentPopup();
    look::end_dialog();
}

// ---- The cards --------------------------------------------------------------

AssetImport::Card& AssetImport::add_card(std::string source, ModelOnDisk model, std::vector<assets::ImportMessage> left) {
    // The same model again: its card made anew.
    if (!source.empty())
        for (auto& card : cards_)
            if (card.source == source) {
                card.model = std::move(model);
                card.left = std::move(left);
                card.unit_guessed = card.model.unit_guessed;
                ++card.wanted;
                return card;
            }
    auto& card = cards_.emplace_back();
    card.source = std::move(source);
    card.model = std::move(model);
    card.left = std::move(left);
    card.unit_guessed = card.model.unit_guessed;
    card.settings_time = time_of(settings_of(card.model.file));
    card.model_time = time_of(card.model.file);
    return card;
}

void AssetImport::open_model(const std::string& source) {
    if (!frame_.work || !frame_.work->project()) return;
    const auto file = content_path(frame_.work->project()->content(), source);
    if (!there(file) || !foreign_model(file)) return;
    auto at = std::find_if(cards_.begin(), cards_.end(), [&](const Card& card) { return card.source == source; });
    if (at == cards_.end()) {
        (void)add_card(source, ModelOnDisk{.file = file}, {});
        at = cards_.end() - 1;
    }
    chosen_ = static_cast<std::size_t>(at - cards_.begin());
    at->shown = true;
    open_ = appear_ = true;
}

// The cards seen read at their places, their pictures made; those whose
// files changed read again; those whose files are gone (undone) taken away.
void AssetImport::read_cards() {
    std::size_t reading = 0;
    for (auto& card : cards_) {
        if (ready(card.reading)) {
            auto model = card.reading.get();
            card.had = card.asked;
            if (card.had == card.wanted) {
                card.model = std::move(model);
                // (Written beside it as it was brought in: still a guess.)
                card.unit_guessed = card.model.unit_guessed || (card.unit_guessed && card.model.settings.unit > 0.0f);
                card.key = "import:" + std::to_string(++serial_);
            }
        }
        reading += card.reading.valid() ? 1 : 0;
    }
    const auto begin = [&](Card& card) {
        if (reading >= read_at_once || card.source.empty() || card.reading.valid() || card.had == card.wanted) return;
        ++reading;
        card.asked = card.wanted;
        card.settings_time = time_of(settings_of(card.model.file));
        card.model_time = time_of(card.model.file);
        card.reading = std::async(std::launch::async, [file = card.model.file] { return read_model(file, true); });
    };
    if (chosen_ < cards_.size() && cards_[chosen_].shown) begin(cards_[chosen_]);
    for (auto& card : cards_)
        if (card.shown) begin(card);
    const auto now = std::chrono::steady_clock::now();
    if (now - watched_at_ < std::chrono::milliseconds(400)) return;
    watched_at_ = now;
    const auto chosen = chosen_ < cards_.size() ? cards_[chosen_].source : std::string();
    const auto gone = std::erase_if(cards_, [](const Card& card) { return !card.source.empty() && !card.reading.valid() && !there(card.model.file); });
    if (gone > 0) {
        const auto at = std::find_if(cards_.begin(), cards_.end(), [&](const Card& card) { return card.source == chosen; });
        chosen_ = at == cards_.end() ? 0 : static_cast<std::size_t>(at - cards_.begin());
        if (cards_.empty() && batches_.empty() && error_.empty()) open_ = false;
    }
    for (auto& card : cards_)
        if (!card.source.empty() && !card.reading.valid() && card.had == card.wanted
            && (time_of(settings_of(card.model.file)) != card.settings_time || time_of(card.model.file) != card.model_time))
            ++card.wanted;
}

void AssetImport::change(Card& card, const project::ImportSettings& settings, const std::vector<Member>& members) {
    const auto file = settings_of(card.model.file);
    FileChange step{.file = file, .before = read_text(file)};
    // In its text's places when there is one, its comments kept.
    if (step.before) {
        step.after = step.before;
        for (const auto& member : members)
            if (step.after)
                step.after = member.value.empty() ? core::json5::remove_member(*step.after, {}, member.key) : core::json5::set_member(*step.after, {}, member.key, member.value);
    }
    if (!step.after) step.after = project::import_settings_text(settings);
    if (step.after->empty()) step.after.reset();
    if (step.after == step.before) return;
    std::string error;
    if (!apply_changes({step}, false, error)) {
        error_ = error;
        return;
    }
    error_.clear();
    if (frame_.world)
        frame_.world->undo().push(change_step(trf("Import settings of %s", source_file(card.source).c_str()), {step}, [this](const std::string& problem) {
            if (!problem.empty()) error_ = problem;
        }));
    card.model.settings = settings;
    ++card.wanted;
    card.shown = true;
    frame_.work->build({{project::Root::content, card.source}});
}

ImTextureID AssetImport::picture_of(const Card& card) const {
    if (card.key.empty() || card.model.picture.empty() || !frame_.bridge || !frame_.bridge->picture) return {};
    return frame_.bridge->picture(card.key, model_picture_size, model_picture_size, card.model.picture);
}

void AssetImport::draw() {
    for (auto& card : cards_) card.shown = false;
    if (!frame_.work || !frame_.work->project()) return;
    bool asking = false;
    if (!batches_.empty()) {
        auto& batch = batches_.front();
        asking = batch.read && !batch.answer && std::any_of(batch.read->taken.begin(), batch.read->taken.end(), [](const auto& names) { return !names.empty(); });
        if (asking) ask(batch);
    }
    if (!open_ || (asking && cards_.empty() && error_.empty())) return;
    const float em = ImGui::GetFontSize();
    const auto* viewport = ImGui::GetMainViewport();
    const auto low = viewport->WorkPos;
    const ImVec2 high{low.x + viewport->WorkSize.x, low.y + viewport->WorkSize.y};
    const float width = (std::min)(em * 28.0f, viewport->WorkSize.x);
    const std::string title = std::string(tr("Import")) + window_id;
    if (const auto* window = ImGui::FindWindowByName(title.c_str()); window && window->WasActive && window->HiddenFramesCannotSkipItems == 0) {
        // Its lower edge stays as what it shows grows (upwards, off "Assets" below), whole on the screen.
        const ImVec2 at{(std::max)(low.x, (std::min)(window->Pos.x, high.x - window->Size.x)),
                        (std::min)(high.y, (std::max)(low.y + window->Size.y, window->Pos.y + window->Size.y))};
        if (!ImGui::GetCurrentContext()->MovingWindow) ImGui::SetNextWindowPos(at, ImGuiCond_Always, {0.0f, 1.0f});
    } else {
        // The first time at the Edit picture's bottom right (its size known with the second frame).
        const auto view = ui::game_view().bottom_right();
        ImGui::SetNextWindowPos({(std::min)(view.x, high.x) - em, (std::min)(view.y, high.y) - em}, ImGuiCond_FirstUseEver, {1.0f, 1.0f});
    }
    ImGui::SetNextWindowSizeConstraints({width, 0.0f}, {width, viewport->WorkSize.y});
    if (std::exchange(appear_, false)) ImGui::SetNextWindowFocus();
    const bool busy = !asking && !batches_.empty() && !batches_.front().names.empty();
    bool keep = true;
    if (!ImGui::Begin(title.c_str(), busy ? nullptr : &keep, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    const float room = width - ImGui::GetStyle().WindowPadding.x * 2.0f;
    if (!error_.empty()) look::note(look::Icon::error, error_.c_str(), look::Tone::bad);
    if (!cards_.empty()) {
        chosen_ = (std::min)(chosen_, cards_.size() - 1);
        ImGui::PushID(static_cast<int>(chosen_));
        draw_card(cards_[chosen_], room);
        ImGui::PopID();
        if (cards_.size() > 1) {
            ImGui::Separator();
            draw_list(room);
        }
    }
    if (busy) {
        auto& batch = batches_.front();
        if (!cards_.empty()) ImGui::Separator();
        const bool copying = batch.copying.valid();
        ui::wrapped_text((copying ? trf("Copying: %s", batch.names.c_str()) : trf("Reading: %s", batch.names.c_str())).c_str());
        const auto done = batch.progress->done.load(), total = batch.progress->total.load();
        // One big model: how far its reading is, is not known.
        const float share = total > (copying ? 0u : 1u) ? static_cast<float>(static_cast<double>(done) / static_cast<double>(total)) : -1.0f * static_cast<float>(ImGui::GetTime());
        const char* stop = tr("Cancel");
        const float button = look::button_width(look::Icon::none, stop);
        ImGui::ProgressBar(share, {room - button - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFrameHeight()}, "");
        ImGui::SameLine();
        if (look::button(look::Icon::none, stop)) {
            stop_all("stopped in the editor");
            keep = !cards_.empty();
        }
    }
    ImGui::End();
    if (!keep) {
        open_ = false;
        error_.clear();
    }
}

bool AssetImport::escape() {
    const auto* window = ImGui::FindWindowByName(window_id);
    const auto* focused = ImGui::GetCurrentContext()->NavWindow;
    if (!open_ || !window || !(window->Active || window->WasActive) || !focused || focused->RootWindow != window || !window->HasCloseButton) return false;
    open_ = false;
    error_.clear();
    return true;
}

void AssetImport::draw_card(Card& card, const float width) {
    card.shown = true;
    const float em = ImGui::GetFontSize();
    const auto& model = card.model;
    const auto name = source_file(card.source.empty() ? utf8(model.file.filename()) : card.source);
    if (card.source.empty() || model.failure) {
        ui::wrapped_text(name.c_str());
        look::note(look::Icon::error, trf("Not taken: %s", model.failure ? import_words(*model.failure).c_str() : "").c_str(), look::Tone::bad);
        return;
    }
    // Its picture, dragged onto the map.
    const float side = std::floor((std::min)(em * 9.0f, width * 0.4f));
    const auto at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##picture", {side, side});
    const auto state = frame_.work->source(card.source);
    const bool building = frame_.work->building() || !state.known || state.stale;
    const bool failed = !building && state.state == project::SourceState::State::failed;
    const bool on_map = !building && !failed && frame_.world && frame_.world->active();
    const bool hovered = ImGui::IsItemHovered();
    if (on_map && ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("OPENRTS_ASSET", card.source.data(), card.source.size());
        ImGui::TextUnformatted(name.c_str());
        ImGui::EndDragDropSource();
    }
    if (on_map && hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + side, at.y + side}, ImGui::GetColorU32(on_map && hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), look::px(6.0f));
    if (const auto picture = picture_of(card)) list->AddImage(picture, {at.x + 3.0f, at.y + 3.0f}, {at.x + side - 3.0f, at.y + side - 3.0f});

    ImGui::SameLine(0.0f, em * 0.8f);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - side - em * 0.8f);
    ImGui::TextUnformatted(name.c_str());
    if (model.triangles == 0) {
        ImGui::TextDisabled("%s", tr("Reading the model..."));
    } else {
        // What came of it, the height first.
        ImGui::PushStyleColor(ImGuiCol_Text, look::colour::accent_text);
        ImGui::TextUnformatted(trf("Height %s", length_text(model.size[1]).c_str()).c_str());
        ImGui::PopStyleColor();
        ImGui::TextUnformatted(trf("Width %s, length %s", length_text(model.size[0]).c_str(), length_text(model.size[2]).c_str()).c_str());
        ImGui::TextDisabled("%s", trf("Triangles: %s", count_text(model.triangles).c_str()).c_str());
        ImGui::TextDisabled("%s", trf("Textures: %zu", model.images).c_str());
    }
    ImGui::Spacing();
    if (failed) {
        ImGui::PushStyleColor(ImGuiCol_Text, look::colour::bad);
        ImGui::TextUnformatted(state.words.c_str());
        ImGui::PopStyleColor();
    } else if (building) {
        ImGui::TextDisabled("%s", tr("Building..."));
    } else if (on_map) {
        ImGui::TextUnformatted(tr("Drag its picture onto the map"));
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    if (model.triangles == 0) return;

    // What may be put right.
    auto settings = model.settings;
    const auto to_unit = [&](const Unit& unit) {
        settings.unit = unit.metres;
        // The numbers at once, the picture when it is read again.
        const float times = unit.metres / model.unit;
        for (auto& each : card.model.size) each *= times;
        card.model.unit = unit.metres;
        card.unit_guessed = false;
        change(card, settings, {{"unit", core::json5::quote(unit.name)}});
    };
    if (look::begin_form("import_settings", 0.34f)) {
        // The unit, each with the height it would give.
        look::form_row(tr("The file's unit"));
        const auto now = unit_words(model.unit) + (card.unit_guessed ? std::string(", ") + tr("by its size") : std::string());
        if (ImGui::BeginCombo("##unit", now.c_str())) {
            const auto* chosen = unit_of(model.unit);
            for (const auto& unit : units) {
                const auto height = length_text(model.size[1] / model.unit * unit.metres);
                if (ImGui::Selectable(trf("%s: height %s", unit_words(unit.metres).c_str(), height.c_str()).c_str(), chosen == &unit) && chosen != &unit) {
                    to_unit(unit);
                    break;
                }
            }
            ImGui::EndCombo();
        }
        look::form_row(tr("Up in the file"));
        const bool z_up = card.model.up == assets::UpAxis::z;
        if (ImGui::BeginCombo("##up", z_up ? "Z" : "Y")) {
            for (const bool z : {false, true})
                if (ImGui::Selectable(z ? "Z" : "Y", z == z_up) && z != z_up) {
                    settings.up = card.model.up = z ? assets::UpAxis::z : assets::UpAxis::y;
                    change(card, settings, {{"up", core::json5::quote(z ? "z" : "y")}});
                }
            ImGui::EndCombo();
        }
        look::end_form();
    }
    if (bool stands = settings.on_ground; look::checkbox(tr("On the ground, its middle over the point"), &stands)) {
        settings.on_ground = stands;
        change(card, settings, {{"on_ground", stands ? "true" : ""}});
    }
    if (bool both = settings.two_sided; look::checkbox(tr("Its faces seen from both sides"), &both)) {
        settings.two_sided = both;
        change(card, settings, {{"two_sided", both ? "true" : ""}});
    }
    if (on_map && frame_.mast_points) frame_.mast_points(card.source);
    // What it lacks: the first few, the others asked for.
    const auto count = model.notes.size() + card.left.size();
    const auto shown = card.all_notes ? count : (std::min<std::size_t>)(count, 3);
    for (std::size_t i = 0; i < shown; ++i) look::note(look::Icon::warning, import_sentence(i < card.left.size() ? card.left[i] : model.notes[i - card.left.size()]).c_str());
    if (shown < count && look::button(look::Icon::chevron_down, trf("%zu more", count - shown).c_str(), {.quiet = true})) card.all_notes = true;
}

// Several: a row each, a click shows its card.
void AssetImport::draw_list(const float width) {
    const float em = ImGui::GetFontSize();
    const auto& style = ImGui::GetStyle();
    const auto refused = static_cast<std::size_t>(std::count_if(cards_.begin(), cards_.end(), [](const Card& card) { return card.source.empty(); }));
    ImGui::TextDisabled("%s", (refused > 0 ? trf("Models: %zu, not taken: %zu", cards_.size() - refused, refused) : trf("Models: %zu", cards_.size())).c_str());
    const float row = std::floor(em * 2.4f), whole = row + style.ItemSpacing.y;
    const float shown = (std::min)(static_cast<float>(cards_.size()), 5.5f);
    if (ImGui::BeginChild("##models", {width, whole * shown})) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(cards_.size()), whole);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                auto& card = cards_[static_cast<std::size_t>(i)];
                card.shown = true;
                ImGui::PushID(i);
                const auto at = ImGui::GetCursorScreenPos();
                const float end = at.x + ImGui::GetContentRegionAvail().x;
                if (ImGui::Selectable("##row", static_cast<std::size_t>(i) == chosen_, ImGuiSelectableFlags_None, {0.0f, row})) chosen_ = static_cast<std::size_t>(i);
                const bool failed = card.source.empty() || card.model.failure.has_value();
                if (!failed && frame_.world && frame_.world->active() && ImGui::BeginDragDropSource()) {
                    ImGui::SetDragDropPayload("OPENRTS_ASSET", card.source.data(), card.source.size());
                    ImGui::TextUnformatted(source_file(card.source).c_str());
                    ImGui::EndDragDropSource();
                }
                auto* list = ImGui::GetWindowDrawList();
                if (const auto picture = picture_of(card)) {
                    list->AddImage(picture, {at.x + 1.0f, at.y + 1.0f}, {at.x + row - 1.0f, at.y + row - 1.0f});
                } else if (failed) {
                    const char* cross = look::glyph(look::Icon::error);
                    const auto wide = ImGui::CalcTextSize(cross);
                    list->AddText({std::floor(at.x + (row - wide.x) * 0.5f), std::floor(at.y + (row - wide.y) * 0.5f)}, look::u32(look::colour::bad), cross);
                }
                const std::string size = failed ? tr("not taken") : card.model.triangles > 0 ? length_text(card.model.size[1]) : std::string();
                const float size_width = ImGui::CalcTextSize(size.c_str()).x, y = at.y + (row - em) * 0.5f;
                list->AddText({end - size_width - style.FramePadding.x, y}, failed ? look::u32(look::colour::bad) : ImGui::GetColorU32(ImGuiCol_TextDisabled), size.c_str());
                const auto name = source_file(card.source.empty() ? utf8(card.model.file.filename()) : card.source);
                const float stop = end - size_width - style.FramePadding.x - em * 0.6f;
                ImGui::RenderTextEllipsis(list, {at.x + row + em * 0.5f, y}, {stop, y + em * 1.2f}, stop, stop, name.c_str(), nullptr, nullptr);
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
}

// ---- MCP --------------------------------------------------------------------

mcp::json5::Value AssetImport::describe(const Card& card) const {
    const auto& model = card.model;
    if (model.failure || card.source.empty())
        return mcp::object_value({{"file", mcp::string_value(utf8(model.file.filename()))}, {"error", mcp::string_value(model.failure ? model.failure->english() : std::string())}});
    std::vector<mcp::json5::Value> notes;
    for (const auto* list : {&card.left, &model.notes})
        for (const auto& note : *list) notes.push_back(mcp::string_value(note.english()));
    const auto number = [](const float value) { return mcp::number_value(std::round(static_cast<double>(value) * 1e4) / 1e4); };
    const auto* unit = unit_of(model.unit);
    return mcp::object_value({
        {"model", mcp::string_value(card.source)},
        {"height", number(model.size[1])},
        {"width", number(model.size[0])},
        {"length", number(model.size[2])},
        {"unit", unit ? mcp::string_value(unit->name) : mcp::number_value(static_cast<double>(model.unit))},
        {"unit_guessed", mcp::boolean_value(card.unit_guessed)},
        {"up", mcp::string_value(model.up == assets::UpAxis::z ? "z" : "y")},
        {"on_ground", mcp::boolean_value(model.settings.on_ground)},
        {"two_sided", mcp::boolean_value(model.settings.two_sided)},
        {"triangles", mcp::number_value(static_cast<double>(model.triangles))},
        {"textures", mcp::number_value(static_cast<double>(model.images))},
        {"notes", mcp::array_value(std::move(notes))},
    });
}

void AssetImport::settings_tool(const mcp::json5::Value& args, const mcp::Reply& reply) {
    if (!frame_.work || !frame_.work->project()) return reply(mcp::text_result("no project is open", true));
    const auto* given = args.find("model");
    const auto source = given && given->is_string() ? given->string : std::string();
    const auto file = content_path(frame_.work->project()->content(), source);
    if (source.empty() || !there(file) || !foreign_model(file)) return reply(mcp::text_result("no such glTF, OBJ or FBX model in Content/: " + source, true));
    auto now = read_model(file, false);
    if (now.failure) return reply(mcp::text_result(now.failure->english(), true));
    auto settings = now.settings;
    std::vector<Member> members;
    if (const auto* unit = args.find("unit")) {
        const auto* found = std::find_if(std::begin(units), std::end(units), [&](const Unit& each) { return unit->is_string() && unit->string == each.name; });
        if (found == std::end(units)) return reply(mcp::text_result("unit: m, cm, mm, in or ft", true));
        settings.unit = found->metres;
        members.push_back({"unit", core::json5::quote(found->name)});
    }
    if (const auto* up = args.find("up")) {
        if (!up->is_string() || (up->string != "y" && up->string != "z")) return reply(mcp::text_result("up: y or z", true));
        settings.up = up->string == "z" ? assets::UpAxis::z : assets::UpAxis::y;
        members.push_back({"up", core::json5::quote(up->string)});
    }
    if (const auto* flag = args.find("on_ground"); flag && flag->is_boolean()) {
        settings.on_ground = flag->boolean;
        members.push_back({"on_ground", flag->boolean ? "true" : ""});
    }
    if (const auto* flag = args.find("two_sided"); flag && flag->is_boolean()) {
        settings.two_sided = flag->boolean;
        members.push_back({"two_sided", flag->boolean ? "true" : ""});
    }
    open_model(source);
    auto& card = cards_[chosen_];
    if (!members.empty()) {
        error_.clear();
        change(card, settings, members);
        if (!error_.empty()) return reply(mcp::text_result(error_, true));
        now = read_model(file, false);
        if (now.failure) return reply(mcp::text_result(now.failure->english(), true));
        card.unit_guessed = false;
    }
    now.picture = std::move(card.model.picture); // the last one, till the new one is made
    card.model = std::move(now);
    reply(mcp::text_result(core::json5::write(describe(card), {.strict = true})));
}

void AssetImport::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "asset_import",
        .title = "Bring models from the disk into the project",
        .description = "File > Import...: the files (whole paths; a folder too) copied into the open project with what the models among them (glTF, OBJ, FBX) are made of "
                       "(.mtl, .bin, images), their unit and which way is up guessed when the file does not say, then built. One step of the undo. taken: what to do with "
                       "a name the project has already (replace, keep_both (the default), skip, ask: the person is asked in the editor). x and y: a point of the Edit picture (0..1 from its top left) the one "
                       "model is put at. Answers each model's place in Content/, its size in metres and what it lacks.",
        .input_schema = object_schema({{"files", mcp::object_value({{"type", mcp::string_value("array")}, {"items", mcp::object_value({{"type", mcp::string_value("string")}})}})},
                                       {"folder", typed_schema("string", "A folder of Content/ (left out: Models).")},
                                       {"taken", mcp::enum_schema({"replace", "keep_both", "skip", "ask"}, "For the names taken.")},
                                       {"x", typed_schema("number", "0 left .. 1 right of the Edit picture.")},
                                       {"y", typed_schema("number", "0 top .. 1 bottom.")}},
                                      {"files"}),
        .changes = true,
        .call =
            [this](const mcp::json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.work || !frame_.work->project()) return reply(mcp::text_result("no project is open", true));
                Batch batch{.answer = Clash::keep_both, .reply = reply};
                const auto* files = args.find("files");
                std::error_code ec;
                if (files && files->is_array())
                    for (const auto& file : files->items) {
                        auto path = file.is_string() ? from_utf8(file.string) : fs::path();
                        if (!path.is_absolute() || !fs::exists(path, ec)) return reply(mcp::text_result("no such file: " + (file.is_string() ? file.string : std::string("?")), true));
                        batch.files.push_back(std::move(path));
                    }
                if (batch.files.empty()) return reply(mcp::text_result("files: whole paths of files or folders", true));
                if (const auto* taken = args.find("taken"); taken && taken->is_string()) {
                    if (taken->string == "ask") batch.answer.reset();
                    else batch.answer = taken->string == "replace" ? Clash::replace : taken->string == "skip" ? Clash::skip : Clash::keep_both;
                }
                if (const auto* folder = args.find("folder"); folder && folder->is_string() && !folder->string.empty()) {
                    const auto path = core::VirtualPath::parse(folder->string);
                    if (!path) return reply(mcp::text_result("folder: a folder of Content/", true));
                    batch.folder = content_path(frame_.work->project()->content(), path->str());
                }
                if (const auto *x = args.find("x"), *y = args.find("y"); x && y && x->is_number() && y->is_number()) {
                    batch.place = under(static_cast<float>(x->number), static_cast<float>(y->number));
                    if (!batch.place) return reply(mcp::text_result("no ground under that point of the Edit picture", true));
                }
                bring(std::move(batch));
            },
    });
    endpoint.add_tool({
        .name = "asset_import_settings",
        .title = "A model's import settings",
        .description = "Of a glTF, OBJ or FBX model of the project (its path in Content/): opens its card and, with any of unit (\"m\", \"cm\", \"mm\", \"in\", \"ft\"), up "
                       "(\"y\", \"z\"), on_ground, two_sided, sets them (one step of the undo) and builds it again. Answers its size with them.",
        .input_schema = object_schema({{"model", typed_schema("string", "The model's file in Content/.")},
                                       {"unit", mcp::enum_schema({"m", "cm", "mm", "in", "ft"}, "The file's unit.")},
                                       {"up", mcp::enum_schema({"y", "z"}, "The file's axis that points up.")},
                                       {"on_ground", typed_schema("boolean", "Its middle over the origin, its lowest point on it.")},
                                       {"two_sided", typed_schema("boolean", "Every face drawn from behind too.")}},
                                      {"model"}),
        .changes = true,
        .call = [this](const mcp::json5::Value& args, const mcp::Reply& reply) { settings_tool(args, reply); },
    });
}

} // namespace openrts::editor
