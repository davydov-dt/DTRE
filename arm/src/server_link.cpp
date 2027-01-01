// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The АРМ's connection to an openRTS server (server_link.hpp).

#include "server_link.hpp"

#include <openrts/core/core.hpp>
#include <openrts/net/connection.hpp>
#include <openrts/net/datagram.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/v2/signalling.hpp>
#include <openrts/net/voice.hpp>
#include <openrts/ui/text.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace openrts::arm {

namespace sim = signalling::sim;
using ui::tr;
using ui::trf;

struct ServerLink::Shared {
    net::RtsConnection connection;
    std::atomic<int> state = static_cast<int>(State::connecting);
    std::mutex mutex;
    std::string error;
    // The selector's talks that came (the window's thread alone: the wire fills it, the workplace takes it),
    // each speaker's put together from the datagrams; whether they come and go by UDP.
    std::vector<dispatch::VoicePacket> voice_in;
    std::map<std::uint32_t, net::VoiceCollector> voices;
    bool voice_by_udp = false;
};

namespace {

// Why the login failed, in the player's words. The network library says it
// in English for the journals; what it can say is listed here.
std::string refusal_text(const net::LoginResult& result, const std::string& address) {
    // A refusal first: the library fills its error text for one too.
    if (result.refusal) {
        using R = net::v2::RefuseReason;
        if (!result.refusal->needs.empty())
            return trf("the server takes openRTS %s or newer, this АРМ is %s: update openRTS", result.refusal->needs.c_str(), std::string(core::version()).c_str());
        switch (result.refusal->reason) {
        case R::revision: return tr("the server is of another version of openRTS: no protocol revision in common");
        case R::bad_nick: return tr("the name is empty or longer than 15 characters");
        case R::nick_busy: return tr("the name is taken by a player on the server");
        case R::wrong_password: return tr("a wrong dispatcher's password");
        case R::consoles_off: return tr("the server takes no dispatchers' consoles from another computer: it has no dispatcher's password");
        case R::not_a_dispatcher: return tr("the name is not in the server's list of dispatchers");
        default: break;
        }
        return !result.refusal->text.empty() ? trf("the server refused the console (%s)", result.refusal->text.c_str())
                                             : std::string(tr("the server refused the console"));
    }
    const auto starts = [&](const std::string_view head) { return std::string_view(result.error).substr(0, head.size()) == head; };
    if (starts("cannot connect to")) return trf("the server %s does not answer: it is not started, its port is closed or the address is wrong", address.c_str());
    if (starts("cannot resolve")) return trf("the address %s is not found: check the server's name", address.c_str());
    if (starts("bad server address")) return trf("%s is not a server's address: it is a host or host:port", address.c_str());
    if (starts("the network is not available")) return tr("the network is not available on this computer");
    if (starts("a nickname has")) return tr("the name is empty or longer than 15 characters");
    if (starts("the server speaks only RTS's protocol")) return tr("the server speaks only RTS's protocol: the АРМ needs an openRTS server");
    if (starts("no reply to the login")) return tr("the server did not answer the login in time");
    if (starts("the server closed the connection")) return tr("the server closed the connection during the login");
    if (!result.error.empty()) return trf("no connection to the server (%s)", result.error.c_str());
    return tr("the server refused the console");
}

class NetWire final : public sim::Wire {
public:
    explicit NetWire(std::shared_ptr<ServerLink::Shared> shared) : shared_(std::move(shared)) {}

    [[nodiscard]] bool up() const override { return shared_->connection.connected(); }

    void send(const signalling::wire::Type type, std::string text) override {
        (void)shared_->connection.send_message(static_cast<net::v2::MessageType>(type), net::v2::encode_signalling(text));
    }

    [[nodiscard]] bool receive(std::uint32_t& type, std::string& text) override {
        if (queue_.empty()) {
            // What the game sends a console besides (its map's state, the chat, the radio's talks) is not the
            // АРМ's: left. The selector's talks are, and the UDP they may go by.
            for (const auto& package : shared_->connection.receive()) {
                if (package.id == net::id(net::Package::openrts_udp_offer)) {
                    if (const auto offer = net::decode_openrts_udp_offer(package.body))
                        (void)shared_->connection.open_datagrams(offer->token, offer->port);
                    continue;
                }
                if (package.id != net::id(net::Package::openrts_voice)) continue;
                auto frame = net::decode_voice(package.body);
                if (!frame || !frame->selector) continue;
                auto& in = shared_->voice_in;
                if (in.size() > 500) in.erase(in.begin(), in.begin() + 100); // nobody takes them: the oldest go
                const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
                auto& voice = shared_->voices[frame->speaker];
                for (auto& one : voice.take(std::move(*frame), now))
                    in.push_back({one.speaker, one.sequence, one.last, std::move(one.opus), one.begins, one.restored});
            }
            if (const bool live = shared_->connection.datagrams_live(); live != shared_->voice_by_udp) {
                shared_->voice_by_udp = live;
                std::cout << (live ? tr("net: the voice by UDP") : tr("net: the voice by TCP (no UDP answer)")) << std::endl;
            }
            for (auto& message : shared_->connection.messages()) {
                if (!net::v2::is_signalling(message.type)) continue;
                if (auto decoded = net::v2::decode_signalling(message.body)) queue_.emplace_back(message.type, std::move(*decoded));
            }
        }
        if (queue_.empty()) return false;
        type = queue_.front().first;
        text = std::move(queue_.front().second);
        queue_.pop_front();
        return true;
    }

private:
    std::shared_ptr<ServerLink::Shared> shared_;
    std::deque<std::pair<std::uint32_t, std::string>> queue_;
};

} // namespace

ServerLink::ServerLink(ServerAsk ask) : ask_(std::move(ask)), shared_(std::make_shared<Shared>()) {
    shared_->connection.set_program("openrts-arm " + core::version_text());
    // By TCP over a stalled link: words a second old are worth nothing when it moves again.
    shared_->connection.set_expiry(net::id(net::Package::openrts_voice), 1000);
    // The thread keeps the connection alive until its login ends, whatever happens to the window meanwhile.
    std::thread([shared = shared_, ask = ask_] {
        const auto result = shared->connection.connect(ask.address, net::from_utf8(ask.nick), 10000, true, net::from_utf8(ask.password), net::Protocol::v2);
        if (result.ok()) {
            shared->state = static_cast<int>(State::up);
            return;
        }
        {
            std::lock_guard lock(shared->mutex);
            shared->error = refusal_text(result, ask.address);
        }
        shared->state = static_cast<int>(State::failed);
    }).detach();
}

ServerLink::~ServerLink() {
    if (static_cast<State>(shared_->state.load()) != State::connecting) shared_->connection.close();
}

ServerLink::State ServerLink::state() const {
    const auto state = static_cast<State>(shared_->state.load());
    if (state == State::up && !shared_->connection.connected()) return State::lost;
    return state;
}

std::string ServerLink::error() const {
    if (state() == State::lost) {
        if (const auto bye = shared_->connection.bye(); bye && !bye->text.empty()) return trf("the server closed the connection (%s)", bye->text.c_str());
        return tr("the connection to the server is lost");
    }
    std::lock_guard lock(shared_->mutex);
    return shared_->error;
}

std::unique_ptr<sim::Wire> ServerLink::wire() {
    return std::make_unique<NetWire>(shared_);
}

void ServerLink::send_voice(const dispatch::VoicePacket& packet) {
    if (state() != State::up) return;
    net::VoiceFrame frame;
    frame.sequence = packet.sequence;
    frame.last = packet.last;
    frame.selector = true;
    frame.opus = packet.opus;
    shared_->connection.send_voice(std::move(frame));
}

std::vector<dispatch::VoicePacket> ServerLink::take_voice() {
    return std::exchange(shared_->voice_in, {});
}

double ServerLink::round_trip_ms() const {
    return static_cast<State>(shared_->state.load()) == State::up ? shared_->connection.round_trip_ms() : -1.0;
}

} // namespace openrts::arm
