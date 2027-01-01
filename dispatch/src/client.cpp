// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A console's end of its session: the messages sorted out (client.hpp).

#include <openrts/dispatch/client.hpp>

#include <openrts/signalling/graph_marks.hpp>

#include <algorithm>
#include <utility>
#include <variant>

namespace openrts::dispatch {

namespace sg = signalling;

namespace {

template <class... Ts> struct overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts> overloaded(Ts...) -> overloaded<Ts...>;

constexpr std::size_t journal_limit = 4000;

} // namespace

Client::Client(sg::Session& s) : session(s) {
    mirror.infra = s.hello().infra;
    // The line as it stands before anything is known, until the server's
    // snapshot comes: a seat's windows are drawn at once, and every object
    // of the line has its state to read (testers 2026-12-22: the seats' and
    // the faults' panels read the stations and the switches of an empty
    // state and crashed). mirror.valid stays false till then.
    if (mirror.infra) mirror.state = sg::initial_state(*mirror.infra);
    link = s.connected();
}

void Client::set_coding(sg::CodedLine coding) {
    if (coding == coded_line_ && coding_of_ == mirror.infra) return;
    coded_line_ = std::move(coding);
    coding_of_ = mirror.infra;
    coding_.reset();
    coded_.clear();
    if (coded_line_.sections.empty() || !coding_of_) return;
    coded_.resize(coding_of_->sections.size(), 0);
    for (const auto s : coded_line_.sections)
        if (ix(s) < coded_.size()) coded_[ix(s)] = 1;
    coding_ = std::make_unique<sg::Coding>(*coding_of_, *sg::AspectTable::built_in());
    coding_->settings = coded_line_.settings;
}

void Client::pump() {
    replies.clear();
    previews.clear();
    std::vector<sg::Message> messages;
    session.poll(messages);
    bool resync = false;
    for (auto& message : messages) {
        std::visit(overloaded{
                       [&](sg::Snapshot& m) {
                           mirror.apply(m);
                           resync = false;
                       },
                       [&](sg::Changes& m) {
                           if (!mirror.apply(m)) resync = true;
                       },
                       [&](sg::Digest& m) {
                           if (!mirror.check(m)) resync = true;
                       },
                       [&](sg::Reply& m) { replies.push_back(std::move(m)); },
                       [&](sg::JournalEntry& m) {
                           journal.push_back(std::move(m));
                           if (journal.size() > journal_limit) journal.erase(journal.begin(), journal.begin() + static_cast<std::ptrdiff_t>(journal_limit / 4));
                       },
                       [&](sg::Clock& m) { clock = m; },
                       [&](sg::Link& m) { link = m.up; },
                       [&](sg::PreviewAnswer& m) { previews.push_back(std::move(m)); },
                       [&](sg::GraphEvent& m) {
                           graph.push_back(std::move(m));
                           merged_stale_ = true;
                       },
                       [&](sg::GraphMark& m) {
                           merged_stale_ = true;
                           const auto it = std::find_if(marks.begin(), marks.end(), [&](const sg::GraphMark& other) { return other.id == m.id; });
                           if (m.removed) {
                               if (it != marks.end()) marks.erase(it);
                           } else if (it != marks.end()) {
                               *it = std::move(m);
                           } else {
                               marks.push_back(std::move(m));
                           }
                       },
                       [&](sg::VoiceState& m) { voice = std::move(m); },
                       [&](sg::VoiceNote& m) {
                           voice_notes.push_back(std::move(m));
                           if (voice_notes.size() > 200) voice_notes.erase(voice_notes.begin());
                       },
                       [&](sg::Document& m) {
                           const auto it = std::find_if(documents.begin(), documents.end(), [&](const sg::Document& d) { return d.id == m.id; });
                           if (it != documents.end()) *it = std::move(m);
                           else documents.push_back(std::move(m));
                       },
                   },
                   message);
    }
    if (resync) {
        ++resyncs;
        session.resync();
    }
}

const std::vector<sg::GraphEvent>& Client::events() const {
    if (std::none_of(marks.begin(), marks.end(), [](const sg::GraphMark& m) { return m.kind == sg::GraphMark::Kind::hand; })) return graph;
    if (merged_stale_) {
        merged_ = sg::with_hand_marks(graph, marks);
        merged_stale_ = false;
    }
    return merged_;
}

std::vector<const sg::TrainMark*> Client::left_to_right() const {
    std::vector<const sg::TrainMark*> out;
    out.reserve(state().trains.size());
    for (const auto& t : state().trains) out.push_back(&t);
    const auto place = [&](const sg::TrainMark* t) {
        const auto it = train_places.find(t->id);
        return it == train_places.end() ? std::pair{1, std::int64_t{0}} : std::pair{0, it->second};
    };
    std::stable_sort(out.begin(), out.end(), [&](const sg::TrainMark* a, const sg::TrainMark* b) { return place(a) < place(b); });
    return out;
}

std::string Client::time_text(const sg::Tick tick) const { return sg::clock_text(tick, session.hello().start_s); }

bool Client::mine(const sg::Actor& actor) const {
    const auto& you = session.hello().you;
    return actor.user == you.user && actor.role == you.role;
}

bool Client::commands(const sg::StationId station) const {
    if (!mirror.valid || station == sg::StationId::none) return false;
    const auto& s = mirror.state.stations[sg::ix(station)];
    const auto& you = session.hello().you;
    // A seat answers for its own stations: a ДНЦ for those of his dispatch sections.
    if (!you.answers_for(station)) return false;
    if (you.role == sg::Role::dnc) return s.control == sg::Control::dc;
    if (you.role == sg::Role::hump) {
        const auto* hump = infra().hump_of(station);
        const auto h = hump ? static_cast<std::size_t>(hump - infra().humps.data()) : 0;
        return hump && h < mirror.state.humps.size() && mirror.state.humps[h].user == you.user;
    }
    if (you.role == sg::Role::dsp) return s.control == sg::Control::dsp && s.user == you.user;
    return you.role == sg::Role::admin;
}

} // namespace openrts::dispatch
