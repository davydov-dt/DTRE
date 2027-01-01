// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A console's session with the simulator in the same process
// (include/openrts/signalling/sim/local_session.hpp).

#include <openrts/signalling/sim/local_session.hpp>

#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>

namespace openrts::signalling::sim {

using ui::tr;
using ui::trf;

namespace {

constexpr Tick digest_period = 50;     // 5 s
constexpr Tick bot_answer = 20;        // a called bot «answers» after 2 s
constexpr Tick document_delivery = 20; // a document reaches the train
constexpr Tick document_reading = 80;  // and its driver confirms it

} // namespace

LocalSession::LocalSession(Simulator& sim, Role role, StationId station, SeatOf seat) : sim_(sim), people_(seat.people), level_(seat.level) {
    hello_.infra = sim.line().infra;
    hello_.line = sim.line().name;
    hello_.you = Actor{seat.user, seat.session, role, std::move(seat.districts)};
    hello_.your_name = seat.name.empty() ? std::string(tr("you")) : std::move(seat.name);
    hello_.station = role != Role::dnc ? station : StationId::none;
    hello_.settings = sim.world().settings();
    hello_.start_s = sim.start_s();
    hello_.simulator = true;
    hello_.voice = true;
    hello_.people = people_ != nullptr;
    up_ = sim.link_up();
    if (up_) snapshot();
    else queue_.push_back(Link{false});
    refresh_voice();
}

JournalEntry LocalSession::for_console(JournalEntry entry) const {
    entry.role = for_level(level_, entry.role);
    return entry;
}

bool LocalSession::connected() const {
    return up_;
}

void LocalSession::snapshot() {
    Snapshot whole{sim_.world().state()};
    for_level(level_, whole.state);
    queue_.push_back(std::move(whole));
    last_seq_ = sim_.world().state().tick;
}

void LocalSession::set_clock(int speed, bool paused) {
    speed_ = speed;
    paused_ = paused;
}

std::uint64_t LocalSession::send(CommandBody body, std::string reason, std::uint64_t confirm) {
    if (!up_) return 0;
    return sim_.submit(hello_.you, std::move(body), std::move(reason), confirm);
}

void LocalSession::preview(std::uint64_t id, const SetRoute& request) {
    if (!up_) return;
    auto p = sim_.world().preview(request);
    queue_.push_back(PreviewAnswer{id, p.route, std::move(p.reasons), std::move(p.chain)});
}

void LocalSession::resync() {
    if (up_) snapshot();
}

void LocalSession::on_step(const StepOutput& out) {
    const auto& state = sim_.world().state();
    const bool link = sim_.link_up();
    if (!link) {
        if (up_) {
            up_ = false;
            queue_.push_back(Link{false});
        }
        // The server goes on without this console; its journal is told after the link is back.
        for (const auto& e : out.world.journal) missed_.push_back(e);
        return;
    }
    if (!up_) {
        up_ = true;
        queue_.push_back(Link{true});
        snapshot();
        for (auto& e : missed_) queue_.push_back(for_console(std::move(e)));
        missed_.clear();
    } else if (!out.world.changes.empty()) {
        auto changes = make_changes(state, out.world.changes, last_seq_);
        for_level(level_, changes);
        queue_.push_back(std::move(changes));
        last_seq_ = state.tick;
    }
    for (const auto& r : out.world.replies)
        if (r.actor.user == hello_.you.user && r.actor.role == hello_.you.role) {
            auto reply = r;
            for_level(level_, reply.reasons);
            queue_.push_back(std::move(reply));
        }
    for (const auto& e : out.world.journal) queue_.push_back(for_console(e));
    if (state.tick % digest_period == 0) {
        if (level_ >= state_level) {
            queue_.push_back(Digest{state.tick, state_hash(state, sim_.infra())});
        } else {
            // The hash of what that console has: the state in its words.
            State known = state;
            for_level(level_, known);
            queue_.push_back(Digest{state.tick, state_hash(known, sim_.infra())});
        }
    }

    // The selector's stand-ins.
    for (std::size_t i = 0; i < rings_.size();) {
        if (rings_[i].answer_at > state.tick) {
            ++i;
            continue;
        }
        const auto station = rings_[i].station;
        rings_.erase(rings_.begin() + static_cast<std::ptrdiff_t>(i));
        voice_sent_ = false;
        const auto& name = sim_.infra().at(station).name;
        if (hello_.you.role == Role::dnc) {
            std::erase(voice_.channel.ringing, station);
            note(trf("you → %s", name.c_str()), tr("the call is answered (simulator: the other side is a bot)"));
        } else {
            for (auto& n : voice_.neighbours)
                if (n.station == station && n.call == CallState::ringing && !n.incoming) {
                    n.call = CallState::talking;
                    talk_since_[station] = state.tick;
                    note(trf("you → %s", name.c_str()), tr("the call is answered (simulator: the other side is a bot)"));
                }
        }
    }
    refresh_voice();

    for (auto& d : documents_) {
        if (d.status == DocumentStatus::sent && state.tick >= d.sent_at + document_delivery) {
            d.status = DocumentStatus::delivered;
            d.delivered_at = state.tick;
            queue_.push_back(d);
        } else if (d.status == DocumentStatus::delivered && state.tick >= d.sent_at + document_delivery + document_reading) {
            d.status = DocumentStatus::confirmed;
            d.confirmed_at = state.tick;
            queue_.push_back(d);
        }
    }
}

// The graph's events and marks since this console was last told. A console
// that comes late gets what the trains did before it came and the marks that
// stand: its graph is the same as the others'.
void LocalSession::tell_graph() {
    const auto& events = sim_.graph_log();
    const auto dropped = sim_.graph_dropped();
    const auto& log = sim_.mark_log();
    const auto marks_dropped = sim_.marks_dropped();
    if (!graph_told_) {
        graph_told_ = true;
        graph_seen_ = dropped;
        for (const auto& m : sim_.marks())
            if (for_level(level_, m)) queue_.push_back(m);
        marks_seen_ = marks_dropped + log.size();
    }
    for (auto i = static_cast<std::size_t>(std::max(graph_seen_, dropped) - dropped); i < events.size(); ++i) queue_.push_back(events[i]);
    graph_seen_ = dropped + events.size();
    for (auto i = static_cast<std::size_t>(std::max(marks_seen_, marks_dropped) - marks_dropped); i < log.size(); ++i)
        if (for_level(level_, log[i])) queue_.push_back(log[i]);
    marks_seen_ = marks_dropped + log.size();
}

void LocalSession::mark(GraphMark mark) {
    if (!up_) return;
    const std::string name = people_ != nullptr ? hello_.your_name : std::string();
    if (auto why = sim_.mark(mark, hello_.you, name, hello_.station); !why.empty()) {
        JournalEntry e;
        e.tick = sim_.tick();
        e.kind = JournalKind::refusal;
        e.role = hello_.you.role;
        e.user = hello_.you.user;
        e.text = std::move(why);
        queue_.push_back(std::move(e));
    }
}

void LocalSession::poll(std::vector<Message>& out) {
    if (up_) tell_graph();
    for (auto& m : queue_) out.push_back(std::move(m));
    queue_.clear();
    // The clock's origin may move (Simulator::set_start_s): this session's hello goes with it.
    hello_.start_s = sim_.start_s();
    out.push_back(Clock{sim_.tick(), speed_, paused_, hello_.start_s});
}

// --- The selector

void LocalSession::note(std::string who, std::string text, const Tick lasted) {
    queue_.push_back(VoiceNote{sim_.tick(), std::move(who), std::move(text), lasted});
}

VoiceParty LocalSession::holder(StationId station) const {
    VoiceParty p;
    p.station = station;
    if (people_) {
        if (auto seated = people_->dsp_of(station); seated.user != 0) {
            seated.station = station;
            return seated;
        }
    }
    const auto& s = sim_.world().state().stations[ix(station)];
    if (s.control != Control::dsp) return p;
    p.user = s.user;
    p.bot = s.user >= dsp_bot_user;
    if (p.bot) p.name = tr("DSP (a bot)");
    else if (p.user == hello_.you.user || !people_) p.name = hello_.your_name;
    else p.name = people_->name_of(p.user);
    return p;
}

void LocalSession::refresh_voice() {
    if (hello_.you.role == Role::hump) return; // the selector is the station's ДСП's
    const auto& in = sim_.infra();
    VoiceState v = voice_;
    v.available = true;
    v.channel.exists = true;
    v.channel.dnc = {};
    if (hello_.you.role == Role::dnc) {
        v.channel.dnc = VoiceParty{StationId::none, hello_.you.user, hello_.your_name, false};
        v.channel.joined = true;
    } else if (sim_.dnc() == "bot") {
        v.channel.dnc = VoiceParty{StationId::none, dnc_bot_user, tr("DNC (a bot)"), true};
    } else if (people_) {
        v.channel.dnc = people_->dnc_of(hello_.station);
    }
    // The bots' stations sit in the channel; this console when it has joined.
    v.channel.members.clear();
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        const auto p = holder(static_cast<StationId>(i));
        if (p.user == 0) continue;
        bool member = p.bot;
        if (!p.bot && p.user == hello_.you.user) {
            member = hello_.you.role == Role::dsp && v.channel.joined && p.station == hello_.station;
        } else if (!p.bot && people_) {
            const auto* other = people_->console_of(p.user);
            member = other && other->voice_.channel.joined && other->channel_user() == channel_user();
        }
        if (member) v.channel.members.push_back(p);
    }
    v.channel.speaking.clear();
    if (talking_channel_ && v.channel.joined)
        v.channel.speaking.push_back(VoiceParty{hello_.station, hello_.you.user, hello_.your_name, false});
    // The other people who hold the button in this channel: heard by those in it.
    if (people_ && v.channel.joined) {
        for (const auto* other : people_->consoles())
            if (other != this && other->talking_channel_ && other->voice_.channel.joined && other->channel_user() == channel_user())
                v.channel.speaking.push_back(VoiceParty{other->hello_.station, other->hello_.you.user, other->hello_.your_name, false});
    }
    // A call cannot wait for somebody who has left.
    if (people_) {
        if (v.channel.incoming && v.channel.dnc.user == 0) v.channel.incoming = false;
        if (!v.channel.incoming) v.channel.circular = false;
        std::erase_if(v.channel.ringing, [&](const StationId s) { return holder(s).user == 0; });
    }
    // The lines: a ДСП's neighbours by its stretches; the ДНЦ's, every station.
    std::vector<StationId> ends;
    if (hello_.you.role == Role::dnc) {
        for (std::size_t i = 0; i < in.stations.size(); ++i) ends.push_back(static_cast<StationId>(i));
    } else if (hello_.station != StationId::none) {
        for (const auto id : in.stretches_of(hello_.station))
            if (const auto other = in.at(id).a == hello_.station ? in.at(id).b : in.at(id).a;
                other != StationId::none && std::find(ends.begin(), ends.end(), other) == ends.end()) ends.push_back(other);
    }
    std::vector<VoiceNeighbour> lines;
    for (const auto station : ends) {
        VoiceNeighbour n;
        for (const auto& old : voice_.neighbours)
            if (old.station == station) n = old;
        n.station = station;
        n.who = holder(station);
        if (people_ && n.who.user == 0 && n.call != CallState::none) {
            n.call = CallState::none;
            n.incoming = n.speaking = false;
            talk_since_.erase(station);
            std::erase(talking_lines_, station);
        }
        lines.push_back(std::move(n));
    }
    v.neighbours = std::move(lines);
    if (voice_sent_ && v == voice_) return;
    voice_ = std::move(v);
    voice_sent_ = true;
    queue_.push_back(voice_);
}

// The button let go: how long this console spoke into the channel.
void LocalSession::end_channel_talk() {
    if (!talking_channel_) return;
    talking_channel_ = false;
    const Tick lasted = std::max<Tick>(1, sim_.tick() - channel_talk_since_);
    note(tr("you (the selector)"), tr("into the DNC's channel"), lasted);
    if (!people_) return;
    const std::string who = hello_.station == StationId::none ? hello_.your_name
                                                              : trf("%s (%s)", sim_.infra().at(hello_.station).name.c_str(), hello_.your_name.c_str());
    for (auto* other : people_->consoles())
        if (other != this && other->voice_.channel.joined && other->channel_user() == channel_user()) other->note(who, tr("into the DNC's channel"), lasted);
}

std::vector<std::uint32_t> LocalSession::listeners() const {
    std::vector<std::uint32_t> users;
    if (!people_) return users;
    const auto add = [&](const std::uint32_t user) {
        if (user != 0 && user != hello_.you.user && std::find(users.begin(), users.end(), user) == users.end()) users.push_back(user);
    };
    if (talking_channel_ && voice_.channel.joined)
        for (const auto* other : people_->consoles())
            if (other != this && other->voice_.channel.joined && other->channel_user() == channel_user()) add(other->hello_.you.user);
    for (const auto station : talking_lines_)
        for (const auto& n : voice_.neighbours)
            if (n.station == station && n.call == CallState::talking)
                if (const auto* other = person_at(station)) add(other->hello_.you.user);
    return users;
}

LocalSession* LocalSession::person_at(const StationId station) const {
    if (!people_ || station == StationId::none) return nullptr;
    const auto who = holder(station);
    if (who.user == 0 || who.bot || who.user == hello_.you.user) return nullptr;
    return people_->console_of(who.user);
}

std::uint32_t LocalSession::channel_user() const {
    if (hello_.you.role == Role::dnc) return hello_.you.user;
    if (sim_.dnc() == "bot") return dnc_bot_user;
    return people_ ? people_->dnc_of(hello_.station).user : 0;
}

void LocalSession::peer(const Peer& e) {
    using K = Peer::Kind;
    const auto& in = sim_.infra();
    const std::string who = e.from == StationId::none ? e.name : trf("%s (%s)", in.at(e.from).name.c_str(), e.name.c_str());
    if (hello_.you.role == Role::dnc) {
        // A ДСП's answer to this ДНЦ's «Вызвать».
        if (e.from != StationId::none && (e.kind == K::answer || e.kind == K::decline) && std::erase(voice_.channel.ringing, e.from) > 0)
            note(trf("you → %s", who.c_str()), e.kind == K::answer ? tr("the call is answered") : tr("the call is declined"));
    } else if (e.from == StationId::none) {
        // The ДНЦ's «Вызвать» and its end.
        if (e.kind == K::ring && !voice_.channel.incoming) {
            voice_.channel.incoming = true;
            voice_.channel.circular = e.on;
            note(trf("%s → you", who.c_str()), e.on ? tr("a circular call, it waits for an answer") : tr("a call, it waits for an answer"));
        } else if (e.kind == K::cancel && voice_.channel.incoming) {
            voice_.channel.incoming = false;
            voice_.channel.circular = false;
            note(trf("%s → you", who.c_str()), tr("the call is dropped by the caller"));
        }
    } else {
        for (auto& n : voice_.neighbours) {
            if (n.station != e.from) continue;
            switch (e.kind) {
            case K::ring:
                if (n.call == CallState::none) {
                    n.call = CallState::ringing;
                    n.incoming = true;
                    note(trf("%s → you", who.c_str()), tr("a call, it waits for an answer"));
                } else if (n.call == CallState::ringing && !n.incoming) {
                    // Each has called the other: the line is up.
                    n.call = CallState::talking;
                    talk_since_[e.from] = sim_.tick();
                    note(trf("you and %s", in.at(e.from).name.c_str()), tr("both called: the line is up"));
                    if (auto* other = person_at(e.from)) other->peer(Peer{K::answer, hello_.station, hello_.your_name});
                }
                break;
            case K::cancel:
                if (n.call == CallState::ringing && n.incoming) {
                    n.call = CallState::none;
                    n.incoming = false;
                    note(trf("%s → you", who.c_str()), tr("the call is dropped by the caller"));
                }
                break;
            case K::answer:
                if (n.call == CallState::ringing && !n.incoming) {
                    n.call = CallState::talking;
                    talk_since_[e.from] = sim_.tick();
                    note(trf("you → %s", who.c_str()), tr("the call is answered"));
                }
                break;
            case K::decline:
                if (n.call == CallState::ringing && !n.incoming) {
                    n.call = CallState::none;
                    note(trf("you → %s", who.c_str()), tr("the call is declined"));
                }
                break;
            case K::hang_up:
                if (n.call == CallState::talking) {
                    n.call = CallState::none;
                    n.speaking = false;
                    std::erase(talking_lines_, e.from);
                    const auto since = talk_since_.find(e.from);
                    note(trf("you and %s", in.at(e.from).name.c_str()), tr("a talk, over"),
                         since == talk_since_.end() ? 0 : std::max<Tick>(1, sim_.tick() - since->second));
                    if (since != talk_since_.end()) talk_since_.erase(since);
                }
                break;
            case K::talk:
                if (n.call == CallState::talking) n.speaking = e.on;
                break;
            }
        }
    }
    voice_sent_ = false;
    refresh_voice();
}

void LocalSession::ring_from(StationId station) {
    if (hello_.you.role != Role::dsp) return;
    if (station == StationId::none) {
        voice_.channel.incoming = true;
        note(tr("the DNC → you"), tr("a call, it waits for an answer (simulator: a bot)"));
    } else {
        for (auto& n : voice_.neighbours)
            if (n.station == station && n.call == CallState::none) {
                n.call = CallState::ringing;
                n.incoming = true;
                note(trf("%s → you", sim_.infra().at(station).name.c_str()), tr("a call, it waits for an answer (simulator: a bot)"));
            }
    }
    voice_sent_ = false;
    refresh_voice();
}

void LocalSession::voice(const VoiceAction& a) {
    using K = VoiceAction::Kind;
    const auto& in = sim_.infra();
    const bool dnc = hello_.you.role == Role::dnc;
    const auto line = [&](StationId station) -> VoiceNeighbour* {
        for (auto& n : voice_.neighbours)
            if (n.station == station) return &n;
        return nullptr;
    };
    bool circular = false;
    const auto ring = [&](StationId station) {
        const auto who = holder(station);
        const auto& name = in.at(station).name;
        if (who.user == 0) {
            note(trf("you → %s", name.c_str()), tr("nobody sits there, the call does not go"));
            return;
        }
        if (dnc) {
            if (std::find(voice_.channel.ringing.begin(), voice_.channel.ringing.end(), station) != voice_.channel.ringing.end()) return;
            voice_.channel.ringing.push_back(station);
        } else if (auto* n = line(station); n && n->call == CallState::none) {
            n->call = CallState::ringing;
            n->incoming = false;
        } else {
            return;
        }
        note(trf("you → %s", name.c_str()), tr("a call, it rings"));
        // A person answers himself; a bot, in two seconds.
        if (auto* other = person_at(station)) other->peer(Peer{Peer::Kind::ring, dnc ? StationId::none : hello_.station, hello_.your_name, dnc && circular});
        else rings_.push_back({station, sim_.tick() + bot_answer});
    };
    // The same told to the person at the other end of a line, if there is one.
    const auto tell = [&](const StationId station, const Peer::Kind kind, const bool on = false) {
        if (auto* other = person_at(station)) other->peer(Peer{kind, dnc ? StationId::none : hello_.station, hello_.your_name, on});
    };
    switch (a.kind) {
    case K::join_channel:
        if (!dnc && !voice_.channel.joined) {
            voice_.channel.joined = true;
            note(tr("you (the selector)"), tr("joined the DNC's channel"));
        }
        break;
    case K::leave_channel:
        if (!dnc && voice_.channel.joined) {
            voice_.channel.joined = false;
            end_channel_talk();
            note(tr("you (the selector)"), tr("left the DNC's channel"));
        }
        break;
    case K::call:
        if (a.station != StationId::none && ix(a.station) < in.stations.size()) ring(a.station);
        break;
    case K::call_all:
        if (dnc) {
            note(tr("you → every DSP"), tr("circular: a call to every DSP of the section"));
            circular = true;
            for (std::size_t i = 0; i < in.stations.size(); ++i)
                if (holder(static_cast<StationId>(i)).user != 0) ring(static_cast<StationId>(i));
        }
        break;
    case K::cancel:
        std::erase_if(rings_, [&](const Ring& r) { return a.station == StationId::none || r.station == a.station; });
        if (dnc) {
            const auto ringing = voice_.channel.ringing;
            if (a.station == StationId::none) voice_.channel.ringing.clear();
            else std::erase(voice_.channel.ringing, a.station);
            for (const auto station : ringing)
                if (a.station == StationId::none || station == a.station) tell(station, Peer::Kind::cancel);
        } else if (auto* n = line(a.station); n && n->call == CallState::ringing && !n->incoming) {
            n->call = CallState::none;
            tell(a.station, Peer::Kind::cancel);
        }
        note(a.station == StationId::none ? std::string(tr("you (the selector)")) : trf("you → %s", in.at(a.station).name.c_str()), tr("the call is dropped"));
        break;
    case K::answer:
    case K::decline:
        if (a.station == StationId::none) {
            if (voice_.channel.incoming) {
                voice_.channel.incoming = false;
                voice_.channel.circular = false;
                note(tr("the DNC → you"), a.kind == K::answer ? tr("a call, you answered") : tr("a call, you dropped it"));
                // A person as the ДНЦ: his «Вызвать» stops ringing.
                if (people_ && !dnc)
                    if (auto* other = people_->console_of(people_->dnc_of(hello_.station).user))
                        other->peer(Peer{a.kind == K::answer ? Peer::Kind::answer : Peer::Kind::decline, hello_.station, hello_.your_name});
            }
        } else if (auto* n = line(a.station); n && n->incoming && n->call == CallState::ringing) {
            n->incoming = false;
            n->call = a.kind == K::answer ? CallState::talking : CallState::none;
            if (a.kind == K::answer) talk_since_[a.station] = sim_.tick();
            note(trf("%s → you", in.at(a.station).name.c_str()), a.kind == K::answer ? tr("a call, you answered") : tr("a call, you dropped it"));
            tell(a.station, a.kind == K::answer ? Peer::Kind::answer : Peer::Kind::decline);
        }
        break;
    case K::hang_up:
        if (auto* n = line(a.station); n && n->call == CallState::talking) {
            n->call = CallState::none;
            n->speaking = false;
            std::erase(talking_lines_, a.station);
            const auto since = talk_since_.find(a.station);
            note(trf("you and %s", in.at(a.station).name.c_str()), tr("a talk, over"), since == talk_since_.end() ? 0 : std::max<Tick>(1, sim_.tick() - since->second));
            if (since != talk_since_.end()) talk_since_.erase(since);
            tell(a.station, Peer::Kind::hang_up);
        }
        break;
    case K::talk:
        if (a.station != StationId::none) {
            // A neighbour's line: the other end sees who holds the button.
            std::erase(talking_lines_, a.station);
            if (const auto* n = line(a.station); n && n->call == CallState::talking) {
                if (a.on) talking_lines_.push_back(a.station);
                tell(a.station, Peer::Kind::talk, a.on);
            }
            break;
        }
        if (a.on && voice_.channel.joined && !talking_channel_) {
            talking_channel_ = true;
            channel_talk_since_ = sim_.tick();
        } else if (!a.on) {
            end_channel_talk();
        }
        break;
    }
    voice_sent_ = false;
    refresh_voice();
}

// --- Documents to a driver

void LocalSession::send_document(Document document) {
    if (!up_) return;
    document.id = next_document_++;
    document.status = DocumentStatus::sent;
    document.sent_at = sim_.tick();
    document.from = hello_.you;
    documents_.push_back(document);
    queue_.push_back(std::move(document));
}

} // namespace openrts::signalling::sim
