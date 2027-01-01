// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "signalling_build.hpp"

#include "signalling_data.hpp"
#include "track_built.hpp"
#include "track_tools.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/project/signal_units.hpp>
#include <openrts/project/train_paths.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/signalling/route_corrections.hpp>
#include <openrts/track/items.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <set>
#include <utility>

namespace openrts::editor {

namespace sg = signalling;
using ui::tr;
using ui::trf;

namespace {

// A placed object of the track scene as its world file will have it.
formats::WorldObjectPlacement placement_of(const scene::Object& object, const sg::SignalKey& key) {
    formats::WorldObjectPlacement p;
    p.uid = key.uid;
    if (const auto* model = object.get<scene::Model>()) p.shape_file = core::utf8_path(model->file.path);
    const auto& t = object.transform();
    p.position = {key.tile_x, key.tile_z, t.position.x - key.tile_x * formats::route_tile_size, t.position.y, t.position.z - key.tile_z * formats::route_tile_size};
    return p;
}

} // namespace

SignallingBuild::~SignallingBuild() {
    told_->cancel = true; // (the futures wait for their ends)
}

void SignallingBuild::cancel() { told_->cancel = true; }

// The one under way ends by itself, soon, and nobody waits.
void SignallingBuild::drop() {
    if (!job_.valid()) return;
    told_->cancel = true;
    dropped_.push_back(std::move(job_));
    job_ = {};
}

void SignallingBuild::reset() {
    drop();
    result_.reset();
    drawn_.clear();
    scripts_.reset();
    scripts_of_.reset();
    ++generation_;
}

std::string SignallingBuild::start(const TrackFrame& frame, TrackBuilt& track, SignallingData& data, std::shared_ptr<const formats::SignalConfig> config, const std::string& station) {
    drop();
    const auto* built = track.get(frame);
    const auto* scene = built ? frame.world->scene(SceneKey::track_scene()) : nullptr;
    const auto* inputs = built ? track.inputs(frame) : nullptr;
    if (!scene || !inputs) return track.error().empty() ? std::string(tr("Open the project whose built route the game shows.")) : track.error();
    // Copies of all it needs: the scene is edited meanwhile.
    struct In {
        track::BuiltTrack built;
        project::TrackInputs inputs;
        project::SceneSignalUnits units;
        std::shared_ptr<const project::RouteSignalUnits> original;
        sg::AuthorEdits edits;
        bool side_tracks = false;
        std::vector<formats::WorldObjectPlacement> signals, crossings;
        std::vector<scene::ObjectId> who; // by `signals`
        std::set<std::uint32_t> back;     // the items of heads for the trains the other way
        std::shared_ptr<const formats::SignalConfig> config;
        std::shared_ptr<const formats::SignalScriptFile> scripts;
        std::shared_ptr<const core::Vfs> vfs;
        std::optional<core::VirtualPath> route;
        std::string name, station;
        Drawn drawn;
    };
    auto in = std::make_shared<In>(In{.built = *built,
                                      .inputs = *inputs,
                                      .units = project::scene_signal_units(*scene, *built),
                                      .original = track.signal_units(frame),
                                      .edits = data.edits(),
                                      .side_tracks = data.side_tracks(),
                                      .config = std::move(config),
                                      .scripts = {},
                                      .vfs = frame.bridge && frame.bridge->vfs ? frame.bridge->vfs() : nullptr,
                                      .route = {},
                                      .name = frame.project->id,
                                      .station = station,
                                      .drawn = drawn_});
    if (scripts_of_ == in->config) in->scripts = scripts_;
    else scripts_.reset();
    if (frame.frame && frame.frame->route_content) in->route = frame.frame->route_content->route();
    for (const auto* object : scene->ordered()) {
        if (object->parent() || !object->active_in_hierarchy()) continue;
        const auto* signal = object->get<track::TrackSignal>();
        const auto* crossing = signal ? nullptr : object->get<track::TrackLevelCrossing>();
        if (!signal && !crossing) continue;
        const auto key = data.key_of(object->id());
        if (!key) continue;
        auto p = placement_of(*object, *key);
        if (signal) {
            p.kind = formats::WorldObjectKind::signal;
            p.signal_sub_objects = signal->sub_objects;
            for (const auto& head : signal->heads)
                if (const auto it = built->item_numbers.find({object->id(), head.sub_object}); it != built->item_numbers.end()) {
                    p.signal_units.push_back({head.sub_object, it->second});
                    if (head.backward) in->back.insert(it->second);
                }
            in->signals.push_back(std::move(p));
            in->who.push_back(object->id());
        } else {
            p.kind = formats::WorldObjectKind::level_crossing;
            p.crossing_parameters = crossing->parameters;
            p.crossing_flags = crossing->flags;
            p.crossing_tracks = crossing->tracks;
            p.crossing_timing = crossing->timing;
            for (const auto& item : crossing->items)
                if (item.item) p.rail_items.push_back(*item.item);
            p.road_items = crossing->road_items;
            in->crossings.push_back(std::move(p));
        }
    }
    told_ = std::make_shared<Told>();
    job_ = std::async(std::launch::async, [in, told = told_] {
        Out out;
        auto& r = out.result;
        out.drawn = std::move(in->drawn);
        r.edits = in->edits;
        const auto began = std::chrono::steady_clock::now();
        const auto stopped = [&] {
            r.cancelled = told->cancel.load(std::memory_order_relaxed);
            return r.cancelled;
        };
        try {
            r.network = project::built_track_network(in->inputs, in->built);
            if (!r.network) {
                r.error = tr("the track does not build");
                return out;
            }
            // The signals' letters and the track points as the build writes them.
            formats::RouteDatabase database;
            if (const auto file = project::build_signal_units(in->units, in->inputs, *r.network, in->original.get()); !file.bytes.empty()) database = formats::parse_route_database(file.bytes);
            else if (in->original) database = in->original->database;
            if (stopped()) return out;
            told->step = 1;
            const auto places = sg::signal_places(in->signals);
            const auto corrections = in->vfs ? sg::load_route_corrections(*in->vfs, in->name) : sg::RouteCorrections{};
            const auto* lamps = in->config && in->config->ok() ? in->config.get() : nullptr;
            const auto line = [&] {
                auto made = sg::build_route_line(*r.network, database, {}, {}, lamps, nullptr, &in->crossings, 0.0f, corrections,
                                                 {.author = &in->edits, .places = &places, .side_tracks = in->side_tracks, .drawn = &out.drawn, .draw = false, .cancel = &told->cancel});
                r.line = made.line;
                r.error = made.error;
                if (made.questions) r.questions = *made.questions;
                r.cancelled = made.cancelled;
                // Those drawn on the way (a station whose switches an edit names) are kept too.
                for (std::size_t i = 0; made.ok() && i < r.line->diagrams.size(); ++i)
                    if (r.line->diagrams[i].made && !r.line->reused[i]) out.drawn[r.line->stations.stations[i].key] = std::make_shared<const sg::RouteLine::Diagram>(r.line->diagrams[i]);
                return made.ok();
            };
            if (!line()) return out;
            // The station to be tried out has its diagram, and the switches the numbers it gives them.
            const auto& stations = r.line->stations.stations;
            const auto at = static_cast<std::size_t>(std::find_if(stations.begin(), stations.end(), [&](const auto& s) { return s.key == in->station; }) - stations.begin());
            if (!in->station.empty() && at < stations.size()) {
                if (!r.line->reused[at] && !r.line->diagrams[at].made) {
                    told->step = 2;
                    auto drawn = std::make_shared<const sg::RouteLine::Diagram>(sg::draw_station(*r.line, at, {}, &told->cancel));
                    if (stopped()) return out;
                    out.drawn[in->station] = std::move(drawn);
                    if (!line()) return out;
                }
                r.stage.station = in->station;
                if (!lamps || !in->vfs || !in->route) r.stage.note = tr("The route has no sigcfg.dat: the lamps of its signals are not known.");
                else {
                    if (!in->scripts) in->scripts = std::make_shared<formats::SignalScriptFile>(formats::load_signal_scripts(*in->vfs, *in->route, *in->config));
                    // The station's signals and those of the stretches beside it.
                    std::set<std::uint32_t> items;
                    const auto id = r.line->binding.stations[at];
                    const auto& infra = *r.line->infra;
                    for (std::size_t s = 0; id != sg::StationId::none && s < infra.signals.size(); ++s) {
                        const auto& signal = infra.signals[s];
                        const bool beside = signal.stretch != sg::StretchId::none && (signal.stretch == infra.at(id).left || signal.stretch == infra.at(id).right);
                        if (signal.station == id || beside) items.insert(r.line->binding.signal_items[s].begin(), r.line->binding.signal_items[s].end());
                    }
                    std::vector<formats::WorldObjectPlacement> theirs;
                    for (const auto& p : in->signals)
                        if (std::any_of(p.signal_units.begin(), p.signal_units.end(), [&](const auto& u) { return items.contains(u.track_item); })) theirs.push_back(p);
                    r.stage.signals = std::make_shared<simulation::SignalSystem>(*r.network, in->config, in->scripts, std::move(theirs));
                    r.stage.signals->set_dispatched(true);
                    out.scripts = in->scripts;
                }
            }
            r.objects.assign(r.line->track.signals.size(), 0);
            r.back.assign(r.line->track.signals.size(), false);
            std::map<std::uint32_t, scene::ObjectId> by_item;
            for (std::size_t i = 0; i < in->signals.size(); ++i)
                for (const auto& u : in->signals[i].signal_units) by_item.emplace(u.track_item, in->who[i]);
            for (std::size_t i = 0; i < r.objects.size(); ++i)
                for (const auto item : r.line->track.signals[i].items)
                    if (const auto it = by_item.find(item); it != by_item.end()) {
                        r.objects[i] = it->second;
                        r.back[i] = in->back.contains(item);
                        r.signals.emplace(it->second, static_cast<std::int32_t>(i));
                        break;
                    }
            r.questions = sg::questions(*r.line, r.edits, &r.hidden);
            r.stations = sg::station_summaries(*r.line, r.questions);
        } catch (const std::exception& e) {
            r.line.reset();
            r.error = e.what();
        }
        r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        return out;
    });
    scripts_of_ = in->config;
    return {};
}

bool SignallingBuild::take(const bool wait) {
    std::erase_if(dropped_, [](auto& job) { return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    if (!job_.valid() || (!wait && job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)) return false;
    auto out = job_.get();
    drawn_ = std::move(out.drawn);
    if (out.scripts) scripts_ = out.scripts;
    if (out.result.cancelled) return true;
    // The diagrams of stations that are no more.
    if (out.result.line) {
        std::set<std::string> there;
        for (const auto& s : out.result.line->stations.stations) there.insert(s.key);
        std::erase_if(drawn_, [&](const auto& d) { return !there.contains(d.first); });
    }
    result_ = std::make_shared<const SignallingResult>(std::move(out.result));
    ++generation_;
    return true;
}

} // namespace openrts::editor
