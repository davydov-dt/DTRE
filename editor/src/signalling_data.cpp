// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "signalling_data.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/project/files.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/signalling/author.hpp>
#include <openrts/track/items.hpp>
#include <openrts/ui/text.hpp>

#include <memory>
#include <system_error>
#include <utility>

namespace openrts::editor {

namespace sg = signalling;
using ui::tr;
using ui::trf;

namespace {

std::string bytes_of(const std::filesystem::path& file) { return project::read_file_text(file).text.value_or(std::string()); }

} // namespace

std::filesystem::path SignallingData::file() const { return root_ / file_name; }

void SignallingData::update(const project::Project* project, World* world) {
    const auto root = project && world && world->active() ? project->content() : std::filesystem::path();
    world_ = root.empty() ? nullptr : world;
    if (root != root_) {
        root_ = root;
        read();
        return;
    }
    if (root_.empty()) return;
    std::error_code error;
    const auto stamp = std::filesystem::exists(file(), error) ? std::filesystem::last_write_time(file(), error) : std::filesystem::file_time_type{};
    // Another program's change: taken while nothing here waits (its other sections are kept by save() all the same).
    if (stamp != stamp_ && !unsaved()) read();
}

void SignallingData::read() {
    ++revision_;
    edits_ = {};
    saved_.clear();
    saved_edits_ = {};
    problem_.clear();
    side_tracks_ = sg::side_tracks_coded(nullptr);
    aspects_.clear();
    aspect_notes_.clear();
    stamp_ = {};
    if (root_.empty()) return;
    std::error_code error;
    if (!std::filesystem::exists(file(), error)) return;
    stamp_ = std::filesystem::last_write_time(file(), error);
    saved_ = bytes_of(file());
    std::vector<std::string> wrong;
    const auto read = sg::parse_signalling_file(saved_, wrong);
    if (!read) {
        problem_ = tr("signalling.json5 does not read, nothing is written into it:");
        for (const auto& what : wrong) problem_ += "\n" + what;
        return;
    }
    edits_ = held(read->edits);
    saved_edits_ = read->edits;
    side_tracks_ = sg::side_tracks_coded(&*read);
    aspects_ = read->aspects;
    if (aspects_.empty()) return;
    const auto table = root_ / core::utf8_path(aspects_);
    if (std::filesystem::exists(table, error)) aspect_notes_ = sg::aspect_notes(bytes_of(table));
    else aspect_notes_ = {trf("aspects: there is no file %s", aspects_.c_str())};
}

std::optional<sg::SignalKey> SignallingData::key_of(const scene::ObjectId signal) {
    if (!world_) return std::nullopt;
    const auto ref = world_->game_ref({SceneKey::track_scene(), signal});
    if (!ref) return std::nullopt;
    return sg::SignalKey{ref->tile_x, ref->tile_z, ref->uid};
}

std::optional<scene::ObjectId> SignallingData::signal_at(const sg::SignalKey& key) {
    if (!world_) return std::nullopt;
    const auto found = world_->by_uid(key.tile_x, key.tile_z, key.uid);
    if (!found || !found->scene.track) return std::nullopt;
    const auto* object = world_->find(*found);
    if (!object || !object->get<track::TrackSignal>()) return std::nullopt;
    return found->id;
}

SignallingData::Edits SignallingData::held(const sg::AuthorEdits& edits) {
    Edits out;
    std::map<sg::SignalKey, Edits::Signal> all;
    for (const auto& [key, functions] : edits.signals) all[key].functions = functions;
    for (const auto& [key, group] : edits.groups) all[key].group = group;
    for (auto& [key, signal] : all) {
        signal.at = key;
        if (const auto id = signal_at(key)) out.signals[*id] = std::move(signal);
        else out.gone[key] = std::move(signal);
    }
    out.rest = edits;
    out.rest.signals.clear();
    out.rest.groups.clear();
    return out;
}

sg::AuthorEdits SignallingData::edits() {
    auto out = edits_.rest;
    for (auto& [id, signal] : edits_.signals) {
        if (const auto now = key_of(id)) signal.at = *now;
        if (signal.functions) out.signals[signal.at] = *signal.functions;
        if (signal.group) out.groups[signal.at] = *signal.group;
    }
    for (auto it = edits_.gone.begin(); it != edits_.gone.end();) {
        if (it->second.functions) out.signals.emplace(it->first, *it->second.functions);
        if (it->second.group) out.groups.emplace(it->first, *it->second.group);
        // It is there after all (deleted when the file was written, brought back since).
        if (const auto id = signal_at(it->first); id && !edits_.signals.contains(*id)) {
            edits_.signals[*id] = it->second;
            it = edits_.gone.erase(it);
        } else ++it;
    }
    return out;
}

std::string SignallingData::set(const sg::AuthorEdits& next, const std::string& name) {
    if (!active()) return tr("Open the project whose built route the game shows.");
    if (!problem_.empty()) return problem_;
    if (world_->stepping()) return tr("A gesture is under way: finish it first.");
    if (next == edits()) return {};
    struct Both {
        Edits before, after;
    };
    const auto both = std::make_shared<Both>(Both{edits_, held(next)});
    edits_ = both->after;
    ++revision_;
    const auto weight = [](const Edits& e) { return 256 * (e.signals.size() + sg::edits_count(e.rest)) + 64 * e.rest.hidden_doubts.size(); };
    const std::size_t bytes = 512 + weight(both->before) + weight(both->after);
    // (Of another project's file by then: the undo's steps go with their project.)
    world_->undo().push({.name = name,
                         .undo =
                             [this, both] {
                                 edits_ = both->before;
                                 ++revision_;
                             },
                         .redo =
                             [this, both] {
                                 edits_ = both->after;
                                 ++revision_;
                             },
                         .bytes = bytes});
    return {};
}

std::optional<std::string> SignallingData::text() {
    const auto now = edits();
    if (now.empty() && saved_.empty()) return std::string();
    return sg::write_author_edits(saved_, now);
}

bool SignallingData::unsaved() {
    if (!active() || !problem_.empty()) return false;
    // A signal being dragged is where it was till it is let go.
    if (world_->stepping()) return answer_.unsaved;
    if (answer_.edits != revision_ || answer_.track != world_->track_revision())
        answer_ = {.edits = revision_, .track = world_->track_revision(), .unsaved = edits() != saved_edits_};
    return answer_.unsaved;
}

bool SignallingData::save(std::string& error) {
    if (!unsaved()) return true;
    // Over the file as it is now: what another program changed in it beside the edits stays.
    std::error_code ec;
    saved_ = std::filesystem::exists(file(), ec) ? bytes_of(file()) : std::string();
    const auto bytes = text();
    if (!bytes) {
        error = tr("signalling.json5 was changed by another program and does not read now: put it right, then save again.");
        return false;
    }
    if (!project::write_file_text(file(), *bytes)) {
        error = trf("%s: cannot be written", file_name);
        return false;
    }
    saved_ = *bytes;
    saved_edits_ = edits();
    stamp_ = std::filesystem::last_write_time(file(), ec);
    answer_ = {};
    return true;
}

void SignallingData::unsaved_parts(std::vector<UnsavedPart>& out) {
    if (!unsaved()) return;
    if (const auto bytes = text()) out.push_back({.unit = {unit_kind, file_name}, .version = core::hash64(*bytes)});
}

project::AutosaveStore::Make SignallingData::unsaved_files() {
    const auto bytes = text();
    if (!bytes) return {};
    return [file = project::AutosaveFile{.path = std::string("Content/") + file_name, .bytes = *bytes}] { return std::vector<project::AutosaveFile>{file}; };
}

std::string SignallingData::restore(const project::AutosaveCopy& copy) {
    for (const auto& part : copy.parts) {
        if (part.unit.kind != unit_kind || part.files.empty()) continue;
        std::vector<std::string> wrong;
        const auto read = sg::parse_signalling_file(part.files.front().bytes, wrong);
        if (!read) return std::string(file_name) + ": " + (wrong.empty() ? std::string() : wrong.front());
        edits_ = held(read->edits);
        ++revision_;
    }
    return {};
}

} // namespace openrts::editor
