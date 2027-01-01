// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// «Build the signalling»: the interlocking's line made of the open project's track as it is now, in the background, as the
// server makes it of the built route (signalling/route_line.hpp): the same track, signal names, track labels, crossings and
// corrections, the author's edits over them. The whole graph is made anew each time (a tenth to half a second on the
// biggest routes); the stations' diagrams, nine tenths of the work, are kept: a station's is drawn when it is tried out
// («Check»), again only when the station itself has changed.

#include <openrts/editor/world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/signalling/author.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>

#include <atomic>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace openrts::editor {

struct TrackFrame;
class TrackBuilt;
class SignallingData;

// A station ready to be tried out: its signals as the game has them, theirs alone.
struct SignallingStage {
    std::string station; // DerivedStation::key
    std::shared_ptr<simulation::SignalSystem> signals; // null: the route has no sigcfg.dat, its lamps are not known
    std::string note; // why
};

struct SignallingResult {
    std::shared_ptr<const signalling::RouteLine> line; // null: error
    std::string error;
    bool cancelled = false;
    signalling::AuthorEdits edits; // it was built with
    std::vector<signalling::Question> questions;
    std::size_t hidden = 0; // questions he needs no more
    std::vector<signalling::StationSummary> stations;
    // Of the track scene's signals: RouteTrack::signals of each (two on a mast with heads both ways), and back (0: none).
    std::multimap<scene::ObjectId, std::int32_t> signals;
    std::vector<scene::ObjectId> objects;
    std::vector<bool> back; // it is the object's heads for the trains the other way
    std::shared_ptr<simulation::TrackNetwork> network; // its places on the ground, its switches
    SignallingStage stage;
    double seconds = 0.0;

    // As the stations' rows add up: the ways out past an entry signal, which nobody sets as routes, are not counted.
    [[nodiscard]] std::size_t routes() const {
        std::size_t n = 0;
        for (const auto& s : stations) n += s.routes();
        return n;
    }
};

class SignallingBuild {
public:
    SignallingBuild() = default;
    ~SignallingBuild();
    SignallingBuild(const SignallingBuild&) = delete;
    SignallingBuild& operator=(const SignallingBuild&) = delete;

    // Started: "" or why not. One under way is told to end, its result dropped. `station` (its key, "" none):
    // made ready to be tried out.
    std::string start(const TrackFrame& frame, TrackBuilt& built, SignallingData& data, std::shared_ptr<const formats::SignalConfig> config, const std::string& station);
    void cancel();
    [[nodiscard]] bool running() const noexcept { return job_.valid(); }
    // What it is at now: 0 the track, 1 the stations and the routes, 2 a diagram.
    [[nodiscard]] int step() const noexcept { return job_.valid() ? told_->step.load(std::memory_order_relaxed) : 0; }
    // The result, once it is there (`wait`: waited for). A cancelled one leaves the last.
    bool take(bool wait = false);
    // The last one; null before the first.
    [[nodiscard]] const SignallingResult* result() const noexcept { return result_.get(); }
    [[nodiscard]] std::shared_ptr<const SignallingResult> shared() const noexcept { return result_; }
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }
    void reset();

private:
    using Drawn = std::map<std::string, std::shared_ptr<const signalling::RouteLine::Diagram>>;
    struct Out {
        SignallingResult result;
        Drawn drawn;
        std::shared_ptr<const formats::SignalScriptFile> scripts;
    };
    struct Told {
        std::atomic<bool> cancel{false};
        std::atomic<int> step{0};
    };
    std::future<Out> job_;
    std::shared_ptr<Told> told_ = std::make_shared<Told>(); // the job's own
    std::vector<std::future<Out>> dropped_;                 // told to end, not waited for
    void drop();
    std::shared_ptr<const SignallingResult> result_;
    Drawn drawn_;
    std::shared_ptr<const formats::SignalScriptFile> scripts_; // of the route's sigcfg.dat, read when a station is first tried out
    std::shared_ptr<const formats::SignalConfig> scripts_of_;
    std::uint64_t generation_ = 0;
};

} // namespace openrts::editor
