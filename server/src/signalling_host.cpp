// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The dispatchers' consoles on the server (include/openrts/server/signalling_host.hpp).

#include <openrts/server/signalling_host.hpp>

#include <openrts/core/virtual_path.hpp>
#include <openrts/net/v2/signalling.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdlib>

namespace openrts::server {

namespace sim = signalling::sim;
using ui::tr;
using ui::trf;

SignallingHost::SignallingHost(GameServer& game) : game_(game) {}

SignallingHost::~SignallingHost() {
    game_.set_signalling_handler({});
    game_.set_selector_hears({});
}

std::unique_ptr<SignallingHost> SignallingHost::start(GameServer& game, const std::filesystem::path& line, const bool trainer, std::string& error,
                                                      std::vector<std::string>& lines) {
    auto loaded = sim::load_line(line);
    if (!loaded.ok()) {
        error = trf("the consoles' line: %s", loaded.error.c_str());
        return nullptr;
    }
    std::unique_ptr<SignallingHost> host(new SignallingHost(game));
    host->room_ = std::make_unique<sim::Room>(loaded.line, sim::Room::Options{.trainer = trainer, .voice = game.voice()});
    auto* self = host.get();
    // The selector's voice: the room says who hears a console's microphone.
    game.set_selector_hears([self](const std::uint32_t user) { return self->room_->hears(user); });
    game.set_signalling_handler([self](const std::uint32_t user, const std::uint32_t type, const net::ByteView body) { self->message(user, type, body); });
    const int stations = static_cast<int>(loaded.line->stations.size()), sections = static_cast<int>(loaded.line->sections.size());
    lines.push_back(trainer ? trf("the consoles' line: «%s», %d stations, %d dispatch sections, a trainer's trains; the trainer's menu is open to every console",
                                  loaded.line->name.c_str(), stations, sections)
                            : trf("the consoles' line: «%s», %d stations, %d dispatch sections, a trainer's trains; the trainer's menu is the server's alone",
                                  loaded.line->name.c_str(), stations, sections));
    return host;
}

void SignallingHost::message(const std::uint32_t user, const std::uint32_t type, const net::ByteView body) {
    const auto text = net::v2::decode_signalling(body);
    if (!text) {
        game_.log_line(trf("signalling: a message %u from user %u does not read", static_cast<unsigned>(type), static_cast<unsigned>(user)));
        return;
    }
    ++taken_;
    if (!room_->has(user)) {
        // The bots' numbers are not a person's (signalling/sim/line.hpp).
        if (user >= sim::dnc_bot_user) {
            game_.log_line(trf("signalling: user %u cannot sit at a console: the number is a bot's", static_cast<unsigned>(user)));
            return;
        }
        std::string name;
        for (const auto& u : game_.users())
            if (u.id == user) name = u.nick;
        room_->enter(user, std::move(name));
    }
    room_->receive(user, type, *text);
}

void SignallingHost::step(const double real_seconds) {
    clock_ += real_seconds;
    if (clock_ - people_at_ >= 0.5) {
        people_at_ = clock_;
        room_->set_voice(game_.voice());
        const auto users = game_.users();
        for (const auto& person : room_->people()) {
            const auto it = std::find_if(users.begin(), users.end(), [&](const UserSummary& u) { return u.id == person.user; });
            if (it == users.end() || !it->connected) room_->leave(person.user);
        }
    }
    // The trainer's trains wait for the first console: a line nobody looks at stands still.
    if (!room_->people().empty()) room_->advance(real_seconds);
    for (auto& out : room_->take()) {
        ++sent_;
        sent_bytes_ += out.text.size();
        (void)game_.send_signalling_message(out.user, static_cast<std::uint32_t>(out.type), net::v2::encode_signalling(out.text));
    }
    for (auto& line : room_->take_log()) game_.log_line(std::move(line));
}

std::string SignallingHost::command(const std::vector<std::string>& words) {
    const auto word = words.size() > 1 ? core::fold_case(words[1]) : std::string();
    if (word == "pause" || word == "go") {
        room_->set_clock(room_->speed(), word == "pause");
    } else if (word == "speed" && words.size() > 2) {
        room_->set_clock(std::atoi(words[2].c_str()), room_->paused());
    } else if (word == "restart") {
        room_->restart();
    } else if (!word.empty()) {
        return tr("signalling [pause|go|speed <1..10>|restart]: the consoles' line, its time, its scenario anew");
    }
    const auto& line = room_->line();
    const auto& state = room_->simulator().world().state();
    std::string answer = trf("the consoles' line «%s»: game time %s, the time %s ×%d; messages out %llu (%.1f kB), in %llu", line.name.c_str(),
                             signalling::clock_text(state.tick, room_->simulator().start_s()).c_str(),
                             room_->paused() ? tr("stands (the time)") : tr("runs (the time)"), room_->speed(), static_cast<unsigned long long>(sent_),
                             static_cast<double>(sent_bytes_) / 1000.0, static_cast<unsigned long long>(taken_));
    for (const auto& p : room_->people()) {
        answer += '\n';
        if (!p.seated) {
            answer += trf("  %s: no seat", p.name.c_str());
        } else if (p.role == signalling::Role::dnc) {
            std::string sections;
            for (const auto& s : p.sections) sections += (sections.empty() ? "" : ", ") + s;
            answer += trf("  %s: the DNC of %s", p.name.c_str(), sections.c_str());
        } else {
            answer += trf("  %s: the DSP of %s", p.name.c_str(), line.infra->at(p.station).name.c_str());
        }
    }
    return answer;
}

} // namespace openrts::server
