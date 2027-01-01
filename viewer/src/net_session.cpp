// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "net_session.hpp"
#include <openrts/core/file_time.hpp>

#include <openrts/net/datagram.hpp>

#include <openrts/core/core.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/core/profile.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <iostream>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>

#include <zlib.h>

#include <openrts/dllhost/protocol.hpp>

#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/v2/signalling.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/traffic.hpp>
#include <openrts/simulation/train.hpp>

#include "train_view.hpp"
#include "viewer_state.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

// A player's eye over the figure's soles (packs/people: the driver's).
constexpr double figure_eye = 1.66;

std::optional<std::string> environment(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) return std::nullopt;
    std::string text(value);
    std::free(value);
    return text;
#else
    const char* value = std::getenv(name);
    return value ? std::optional<std::string>(value) : std::nullopt;
#endif
}

// OPENRTS_MP_HELP_SWITCH=<id>:<state>.
std::optional<std::pair<std::uint32_t, std::uint32_t>> test_switch() {
    static const auto value = [] () -> std::optional<std::pair<std::uint32_t, std::uint32_t>> {
        const auto text = environment("OPENRTS_MP_HELP_SWITCH");
        if (!text) return std::nullopt;
        const auto colon = text->find(':');
        if (colon == std::string::npos) return std::nullopt;
        return std::pair{static_cast<std::uint32_t>(std::stoul(text->substr(0, colon))),
                         static_cast<std::uint32_t>(std::stoul(text->substr(colon + 1)))};
    }();
    return value;
}

} // namespace


namespace {

constexpr std::uint16_t P(const net::Package package) noexcept { return net::id(package); }

// The keys a record's cars were given (none: never placed here).
std::vector<std::uint32_t> record_keys(const net::SnapshotTrain& train) {
    std::vector<std::uint32_t> keys;
    for (const auto& car : train.cars)
        if (car.key != 0) keys.push_back(car.key);
    return keys;
}

} // namespace

std::set<std::uint32_t> NetSession::record_keys_but(const net::SnapshotTrain& record) const {
    std::set<std::uint32_t> keys;
    const auto add = [&](const net::SnapshotTrain& other) {
        if (&other == &record) return;
        for (const auto& car : other.cars)
            if (car.key != 0) keys.insert(car.key);
    };
    for (const auto& [_, own] : owned_) add(own.record);
    for (const auto& [_, remote] : remotes_) add(remote.record);
    return keys;
}

namespace {

// The record's cars get their keys here once (TrainView::PlacedTrain::keys):
// a car keeps its key, and its DLL, through couplings and cuts. The key is
// the car of its server uid in the view's world (car_for_server_uid): a
// client that connects again finds the cars it already has.
TrainView::PlacedTrain placed_train(net::SnapshotTrain& train, const simulation::TrackLocation& front, TrainView& trains,
                                    std::set<std::uint32_t> taken) {
    TrainView::PlacedTrain p;
    for (auto& car : train.cars) {
        if (car.key == 0) car.key = trains.car_for_server_uid(car.uid, taken);
        taken.insert(car.key);
        p.keys.push_back(car.key);
    }
    p.name = net::train_name(train);
    p.role = TrainView::Role::standing;
    p.front = front;
    for (const auto& car : train.cars) {
        const auto file = net::car_file(car);
        formats::ConsistEntry entry;
        entry.engine = file.engine;
        entry.uid = car.uid;
        entry.name = file.name;
        entry.folder = file.folder;
        entry.flipped = car.flipped();
        entry.cold = (car.flags & 2u) != 0;
        entry.place_drag = static_cast<std::uint8_t>((car.flags >> 8) & 3u); // the chocks (0x100 / 0x200)
        if (car.handbrake) entry.handbrake = *car.handbrake * 100.0f;
        p.cars.push_back(std::move(entry));
    }
    return p;
}

// The console's category ("Прочий" 0 / "Пассажирский" 1 / "Грузовой" 2) as
// the train's for speed posts (rts1.exe train byte +1).
simulation::TrainCategory category_of(const std::uint16_t subtype) {
    return subtype == 1 ? simulation::TrainCategory::passenger
         : subtype == 2 ? simulation::TrainCategory::freight
                        : simulation::TrainCategory::other;
}

} // namespace

NetSession::NetSession(std::shared_ptr<net::RtsConnection> connection, net::Snapshot snapshot,
                       std::vector<net::ReceivedPackage> early, const bool console, const bool host)
    : connection_(std::move(connection)), snapshot_(std::move(snapshot)), early_(std::move(early)), console_(console),
      host_(host) {
    if (snapshot_.time) time_of_day_ = *snapshot_.time;
    // A stalled link (2026-12-20): a sound's trigger or a voice frame that
    // waited this long is worth nothing when it moves again: dropped. The
    // values, places and looks go by their keys (the newest alone waits).
    if (connection_) {
        connection_->set_expiry(net::id(net::Package::sound_trigger), 5000);
        connection_->set_expiry(net::id(net::Package::openrts_voice), 1000);
    }
    for (const auto& train : snapshot_.trains) {
        if (train.route_left && train.route_left->first >= 0.0f) routes_[train.id] = {train.route_left->first, (train.route_left->second & 1) != 0};
        if (train.names) names_[train.id] = {(*train.names)[0], (*train.names)[1]};
    }
}

void NetSession::restart(std::shared_ptr<net::RtsConnection> connection, net::Snapshot snapshot, std::vector<net::ReceivedPackage> early,
                         TrainView& trains) {
    // The old session's trains off the track: the new one puts the
    // server's back (ours as on a join: driven, or at the controls as the
    // server's helper once its note comes).
    if (trains.helping() != 0) trains.stop_helping();
    for (const auto& [id, remote] : remotes_)
        if (remote.train != 0) trains.remove_train(remote.train);
    for (const auto& [id, own] : owned_)
        if (own.train != 0) trains.remove_train(own.train);
    const auto start = start_;
    auto key = std::move(server_key_);
    auto log = std::move(console_log_);
    const bool console = console_;
    const bool host = host_;
    const auto zone = std::move(radio_zone_), station = std::move(station_zone_);
    *this = NetSession(std::move(connection), std::move(snapshot), std::move(early), console, host);
    // A console's radio zones: the server forgot them with the connection.
    if (!zone.empty()) send_radio_zone(zone);
    if (!station.empty()) send_radio_zone(station, net::RadioChannel::station);
    start_ = start;
    server_key_ = std::move(key);
    console_log_ = std::move(log);
    report_at_ = now() + 10.0;
}

struct NetRejoin::State {
    Ask ask;
    std::atomic<int> attempt = 0;
    std::atomic<bool> failed = false, stop = false;
    std::mutex mutex;
    std::optional<Joined> joined;
    std::string failure;
};

namespace {

// After a login again: the world asked for as on a join (main.cpp's
// wait_for_world): at once for a console, else after the server's word on
// the player (his train assigned, his place as a helper or an owner, its
// answer to openrts_hello), and collected to its end. Nothing when the
// connection breaks again or no world comes in time.
std::optional<NetRejoin::Joined> rejoin_world(net::RtsConnection& connection, const bool console, const std::atomic<bool>& stop) {
    NetRejoin::Joined out;
    bool asked = console;
    if (console) {
        connection.send(net::id(net::Package::snapshot), {});
    } else {
        connection.send(net::id(net::Package::openrts_hello), net::encode_openrts_hello(net::openrts_player_features));
    }
    bool collecting = false, done = false;
    net::WireWriter world;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!stop) {
        for (auto& package : connection.receive()) {
            if (done) {
                out.early.push_back(std::move(package));
                continue;
            }
            if (package.id == net::id(net::Package::server_down) || package.id == net::id(net::Package::snapshot_again)) return std::nullopt;
            if (asked && package.id == net::id(net::Package::login) && package.body.empty()) collecting = true;
            if (collecting) {
                world.frame(package.id, package.body);
                if (package.id == net::id(net::Package::snapshot)) done = true;
                continue;
            }
            // What the session takes from before the world: a helper's
            // note (his place on a train the server runs), the chat.
            const bool keep = package.id == net::id(net::Package::helper) || package.id == net::id(net::Package::openrts_chat);
            if (!asked) {
                bool ask = package.id == net::id(net::Package::openrts_hello);
                if (package.id == net::id(net::Package::train_assign)) {
                    if (const auto assign = net::decode_train_assign(package.body); assign && assign->assign.mine) ask = true;
                }
                if (package.id == net::id(net::Package::helper)) ask = true;
                if (ask) {
                    connection.send(net::id(net::Package::snapshot), {});
                    asked = true;
                }
            }
            if (keep && out.early.size() < 200) out.early.push_back(std::move(package));
        }
        if (done) break;
        if (std::chrono::steady_clock::now() > until) return std::nullopt;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!done) return std::nullopt;
    auto read = net::read_snapshot(world.take());
    for (const auto& problem : read.problems) std::cout << trf("snapshot: %s", problem.c_str()) << '\n';
    out.snapshot = std::move(read.snapshot);
    return out;
}

} // namespace

NetRejoin::NetRejoin(Ask ask) : state_(std::make_shared<State>()) {
    state_->ask = std::move(ask);
    // Its own thread, let go at the end: a try under way (a connect to a
    // host that does not answer waits its timeout) never holds the scene.
    std::thread([state = state_] {
        const auto started = std::chrono::steady_clock::now();
        const auto& ask = state->ask;
        while (!state->stop && std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() < ask.seconds) {
            const int attempt = ++state->attempt;
            auto connection = std::make_shared<net::RtsConnection>();
            connection->set_program(ask.program);
            const auto login = connection->connect(ask.address, net::from_utf8(ask.nick), 5000, ask.console, net::from_utf8(ask.password));
            if (state->stop) return;
            if (login.ok()) {
                std::cout << trf("net: logged in again to %s (attempt %d); asking for the world", ask.address.c_str(), attempt) << std::endl;
                if (auto joined = rejoin_world(*connection, ask.console, state->stop)) {
                    joined->connection = std::move(connection);
                    std::lock_guard lock(state->mutex);
                    state->joined = std::move(joined);
                    return;
                }
                std::cout << trf("net: logging in again, attempt %d: no world came", attempt) << std::endl;
            } else {
                std::cout << trf("net: logging in again, attempt %d: %s", attempt, login.error.c_str()) << std::endl;
                // A refusal no new try changes: the password, the protocol,
                // a console not taken.
                const bool final = login.rts_on_v2 || login.refused == net::id(net::Package::wrong_password) ||
                                   login.refused == net::id(net::Package::bad_version) || login.refused == net::id(net::Package::not_admitted);
                if (final) {
                    std::lock_guard lock(state->mutex);
                    state->failure = login.refusal && !login.refusal->needs.empty()
                                         ? trf("the server takes openRTS %s or newer, this one is %s", login.refusal->needs.c_str(),
                                               std::string(core::version()).c_str())
                                         : login.error;
                    state->failed = true;
                    return;
                }
            }
            for (int i = 0; i < 20 && !state->stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        std::lock_guard lock(state->mutex);
        state->failure = tr("no login within a minute");
        state->failed = true;
    }).detach();
}

NetRejoin::~NetRejoin() { state_->stop = true; }

int NetRejoin::attempt() const noexcept { return std::max(1, state_->attempt.load()); }

bool NetRejoin::failed() const noexcept { return state_->failed; }

std::string NetRejoin::failure() const {
    std::lock_guard lock(state_->mutex);
    return state_->failure;
}

std::optional<NetRejoin::Joined> NetRejoin::take() {
    std::lock_guard lock(state_->mutex);
    return std::exchange(state_->joined, std::nullopt);
}

const NetSession::TrainNames* NetSession::train_names(const std::uint32_t server_train) const {
    const auto it = names_.find(server_train);
    return it == names_.end() ? nullptr : &it->second;
}

std::uint32_t NetSession::train_number(const std::uint32_t server_train) const {
    if (console_state_) {
        for (const auto& t : console_state_->trains) {
            if (t.id == server_train) return t.number;
        }
    }
    return 0;
}

void NetSession::send_train_names(const std::uint32_t server_train, const std::u16string& name, const std::u16string& notes) {
    if (!connection_ || server_train == 0) return;
    net::WireWriter w;
    w.u32(server_train);
    w.text_u32(name);
    w.text_u32(notes);
    connection_->send(net::id(net::Package::train_names), w.data());
    console_log_.push_back(trf("> train %u: name \"%s\", notes %zu characters", server_train, net::to_utf8(name).c_str(), notes.size()));
}

void NetSession::send_retarder(const std::uint32_t retarder, const std::uint32_t point, const float setting) {
    if (!connection_) return;
    connection_->send(net::id(net::Package::track_object_value),
                      net::encode_track_object_value({.object = retarder, .index = point, .value = setting}));
}

void NetSession::send_radio_zone(const net::RadioZone& zone, const net::RadioChannel channel) {
    auto& own = channel == net::RadioChannel::station ? station_zone_ : radio_zone_;
    own = zone;
    net::trim_radio_zone(own);
    if (connection_ && console_)
        connection_->send(net::id(net::Package::openrts_radio_zone), net::encode_radio_zone(radio_zone_, station_channel() ? station_zone_ : net::RadioZone{}));
}

void NetSession::hear_radio(const std::uint32_t channels) {
    if (!station_channel() || channels == radio_heard_told_) return;
    if (!connection_->send_message(net::v2::MessageType::radio_channels, net::v2::encode(net::v2::RadioChannels{.heard = channels}), 1)) return;
    radio_heard_told_ = channels;
    const bool train = (channels & net::radio_channel_bit(net::RadioChannel::train)) != 0;
    const bool station = (channels & net::radio_channel_bit(net::RadioChannel::station)) != 0;
    std::cout << (train && station ? tr("net: the radio: both channels heard") : station ? tr("net: the radio: the station channel heard")
                  : train ? tr("net: the radio: the train channel heard") : tr("net: the radio: no channel heard"))
              << std::endl;
}

void NetSession::send_chat(const net::ChatMessage& message) {
    if (connection_ && chat_server()) connection_->send(net::id(net::Package::openrts_chat), net::encode_chat(message));
}

void NetSession::send_voice(const net::VoiceFrame& frame) {
    if (!connection_ || !voice_server()) return;
    // An older server knows no channel's bit: it is the train radio's there.
    auto sent = frame;
    if (!station_channel()) sent.channel = net::RadioChannel::train;
    connection_->send_voice(std::move(sent));
}

void NetSession::send_radio_call(const net::RadioChannel channel) {
    if (!radio_calls()) return;
    const bool station = channel == net::RadioChannel::station && station_channel();
    connection_->send_message(net::v2::MessageType::radio_call,
                              net::v2::encode(net::v2::RadioCall{.channel = station ? net::RadioChannel::station : net::RadioChannel::train}));
    std::cout << tr("net: radio call sent") << (station ? tr(", the station channel") : "") << std::endl;
}

std::vector<net::v2::RadioCall> NetSession::take_radio_calls() {
    std::vector<net::v2::RadioCall> out;
    const double t = now();
    for (auto& [at, call] : radio_calls_)
        if (t - at < 10.0) out.push_back(std::move(call));
    radio_calls_.clear();
    return out;
}

std::vector<std::pair<std::uint32_t, net::Bytes>> NetSession::take_mods_messages() {
    mods_in_bytes_ = 0;
    return std::exchange(mods_in_, {});
}

bool NetSession::send_mods_message(const std::uint32_t type, const net::Bytes& body) {
    if (!connection_ || connection_->protocol() != 2 || connection_->revision() < net::v2::mods_revision) return false;
    return connection_->send_message(static_cast<net::v2::MessageType>(type), body);
}

bool NetSession::takes_tapes() const noexcept {
    return connection_ && !console_ && !down_ && connection_->protocol() == 2 && connection_->revision() >= net::v2::tapes_revision;
}

bool NetSession::takes_signal_reports() const noexcept {
    return signal_reports_ && connection_ && !console_ && !down_ && connection_->protocol() == 2 && connection_->revision() >= net::v2::signal_reports_revision;
}

bool NetSession::send_signal_report(const net::v2::SignalReport& report) {
    return takes_signal_reports() && connection_->send_message(net::v2::MessageType::signal_report, net::v2::encode(report));
}

bool NetSession::send_tape_part(const net::v2::TapePart& part) {
    return takes_tapes() && connection_->send_message(net::v2::MessageType::tape_part, net::v2::encode(part));
}

std::vector<std::pair<std::uint32_t, std::string>> NetSession::take_signalling() {
    signalling_in_bytes_ = 0;
    return std::exchange(signalling_in_, {});
}

bool NetSession::send_signalling(const std::uint32_t type, const std::string_view text) {
    if (!connection_ || !console_ || connection_->protocol() != 2 || !net::v2::is_signalling(type)) return false;
    return connection_->send_message(static_cast<net::v2::MessageType>(type), net::v2::encode_signalling(text));
}

void NetSession::send_command(const std::string_view line) {
    if (!connection_ || line.empty()) return;
    net::WireWriter w;
    w.text_u32(net::from_utf8(line));
    connection_->send(net::id(net::Package::console_command), w.data());
    console_log_.push_back("> " + std::string(line.size() > 120 ? line.substr(0, 120) : line) + (line.size() > 120 ? "..." : ""));
}

void NetSession::send_place(const net::ConsolePlace& place) {
    if (!connection_ || place.cars.empty()) return;
    // The cars' loads only to a server that takes them (protocol v2 revision
    // 5): an older one drops a place with anything after its notes.
    const bool loads = connection_->protocol() == 2 && connection_->revision() >= net::v2::place_loads_revision;
    connection_->send(net::id(net::Package::console_place), net::encode_console_place(place, loads));
    console_log_.push_back(trf("> %s: %zu cars", net::to_utf8(place.consist).c_str(), place.cars.size()));
}

void NetSession::ask_next_routes(const std::uint32_t train, const bool back) {
    if (!connection_ || train == 0) return;
    connection_->send(net::id(net::Package::console_next), net::encode_console_next_ask({.train = train, .back = back}));
}

void NetSession::send_console_route(const net::ConsoleRouteAsk& ask) {
    if (!connection_) return;
    connection_->send(net::id(net::Package::console_route), net::encode_console_route_ask(ask));
}

void NetSession::send_route(const std::uint32_t server_train, const float length, const bool rear_first) {
    if (!connection_ || server_train == 0) return;
    net::WireWriter w;
    w.u32(server_train);
    w.f32(length);
    w.u8(rear_first ? 1 : 0);
    connection_->send(net::id(net::Package::route_left), w.data());
    if (length < 0.0f) {
        console_log_.push_back(trf("> train %u: route cancelled", server_train));
    } else if (rear_first) {
        console_log_.push_back(trf("> train %u: route %.0f m (rear first)", server_train, length));
    } else {
        console_log_.push_back(trf("> train %u: route %.0f m", server_train, length));
    }
}

void NetSession::signal_passed(const std::uint64_t view_train, const std::uint32_t item, const std::uint8_t aspect) {
    if (!connection_ || console_ || !openrts_server_) return;
    for (const auto& [id, own] : owned_) {
        if (own.train != view_train) continue;
        net::WireWriter w;
        w.u32(id);
        w.u32(item);
        w.u8(aspect);
        connection_->send(net::id(net::Package::openrts_signal_passed), w.data());
        std::cout << trf("net: told the server: train %u passed signal item %u at danger", id, item) << std::endl;
    }
}

std::optional<std::pair<float, bool>> NetSession::route_left(const std::uint32_t server_train) const {
    if (const auto it = routes_.find(server_train); it != routes_.end()) return it->second;
    return std::nullopt;
}

void NetSession::request_junction(const std::uint32_t node, const std::uint32_t branch) {
    if (!connection_ || node == 0) return;
    net::WireWriter w;
    w.u32(node - 1);
    w.u32(branch);
    w.u8(0);
    connection_->send(net::id(net::Package::junction), w.data());
}

void NetSession::ask_junction(const std::uint32_t node, const std::uint32_t branch) {
    if (!connection_ || node == 0) return;
    net::WireWriter w;
    w.u32(node - 1);
    w.u32(branch);
    connection_->send(net::id(net::Package::junction_request), w.data());
}

std::uint32_t NetSession::server_train(const std::uint64_t view_train) const {
    if (view_train == 0) return 0;
    for (const auto& [id, remote] : remotes_) {
        if (remote.train == view_train) return id;
    }
    for (const auto& [id, own] : owned_) {
        if (own.train == view_train) return id;
    }
    return 0;
}

std::uint64_t NetSession::view_train(const std::uint32_t server_train) const {
    if (const auto it = remotes_.find(server_train); it != remotes_.end()) return it->second.train;
    if (const auto it = owned_.find(server_train); it != owned_.end()) return it->second.train;
    return 0;
}

// The link gone, a cab reads the signals here again.
void NetSession::show_rail_codes(TrainView& trains) const {
    std::vector<TrainView::RailsTold> told;
    if (!down_)
        for (const auto& [id, rails] : rail_codes_)
            if (const auto train = view_train(id)) told.push_back({.train = train, .codes = rails.codes, .time = rails.time});
    trains.set_rail_codes(told);
}

std::vector<std::pair<std::uint64_t, float>> NetSession::power_loads() const {
    std::map<std::uint64_t, float> sums;
    const double t = now();
    for (const auto& r : power_reports_)
        if (t - r.at <= 2.5) sums[r.key] += r.power;
    return {sums.begin(), sums.end()};
}

double NetSession::now() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
}

void NetSession::update(simulation::TrackNetwork& network, simulation::SignalSystem* signals, TrainView& trains,
                        const std::optional<formats::RoutePosition>& camera) {
    OPENRTS_ZONE("network");
    const double t = now();
    if (connection_) {
        shared_clock_ = connection_->server_clock();
        if (!world_told_) {
            if (const auto w = connection_->world_taken()) {
                world_told_ = true;
                std::cout << trf("net: protocol 2: the world as one message: %zu KB, %zu packages, %zu trains' structures, %zu looks",
                                 (w->bytes + 1023) / 1024, w->packages, w->structures, w->looks)
                          << std::endl;
            }
        }
        if (!clock_told_ && shared_clock_.ready && shared_clock_.samples >= 3) {
            clock_told_ = true;
            std::cout << trf("net: protocol 2: the server's clock known to within %.1f ms", shared_clock_.error_us / 1000.0) << std::endl;
        }
    }
    // The camera's place, as rts1.exe sends it: four times a second while it
    // moves, every 5 s anyway. The server relays a train's lights, look and
    // sounds only to players within 3 km (audience 4).
    // RTS sends nothing at all while the server pauses (live capture).
    if (connection_ && camera && t >= position_at_ && !paused_) {
        const auto moved = [&] {
            if (!sent_camera_) return true;
            const auto& a = *sent_camera_;
            const double dx = (camera->tile_x - a.tile_x) * 2048.0 + camera->x - a.x;
            const double dz = (camera->tile_z - a.tile_z) * 2048.0 + camera->z - a.z;
            return dx * dx + dz * dz + (camera->y - a.y) * (camera->y - a.y) > 0.25;
        }();
        if (moved || t >= position_at_ + 4.75) {
            net::PlayerPosition p;
            p.tile_x = static_cast<std::int16_t>(camera->tile_x);
            p.tile_z = static_cast<std::int16_t>(camera->tile_z);
            p.x = static_cast<float>(camera->x);
            p.y = static_cast<float>(camera->y);
            p.z = static_cast<float>(camera->z);
            p.train = driven_id(trains); // the train the player is in, the second field (as rts1.exe)
            connection_->send(net::id(net::Package::player_pos), net::encode_player_pos(p), 1); // the newest place only
            sent_camera_ = camera;
            position_at_ = t + 0.25;
            // Revision 4: riding in a train, his place in its car too (the
            // others draw him on their copy of it); once more when he leaves
            // it (train 0). Testers 2026-12-21: players in trains jumped.
            if (connection_->revision() >= net::v2::player_place_revision) {
                net::v2::PlayerPlace place;
                if (const auto ride = trains.camera_in_car()) {
                    if (const auto car = server_car_of(ride->key)) {
                        place.train = car->first;
                        place.car = car->second;
                        place.x = ride->at.x;
                        place.y = ride->at.y;
                        place.z = ride->at.z;
                        place.heading = ride->heading;
                    }
                }
                if (place.train != 0 || riding_sent_) {
                    connection_->send_message(net::v2::MessageType::player_place, net::v2::encode(place), 1); // the newest only
                    riding_sent_ = place.train != 0;
                }
            }
        }
    }
    if (connection_ && !paused_) send_body(trains, t);
    // A remote train the camera comes back to (within 3 km after being
    // beyond): its owner is asked for its whole look again, as rts1.exe
    // asks when it loads the train again (0x4D0228). Meanwhile the server
    // sent its lights, looks and sounds only to cameras near it.
    if (connection_ && sent_camera_ && t >= range_at_ && !paused_) {
        range_at_ = t + 1.0;
        const auto& c = *sent_camera_;
        for (auto& [id, remote] : remotes_) {
            const auto* train = remote.train ? trains.find_train(remote.train) : nullptr;
            const auto front = train ? train->front_end() : std::nullopt;
            if (!front) continue;
            const auto at = front->pose();
            const double dx = (at.tile_x - c.tile_x) * 2048.0 + at.x - c.x;
            const double dz = (at.tile_z - c.tile_z) * 2048.0 + at.z - c.z;
            const double distance = std::sqrt(dx * dx + dz * dz);
            if (!remote.far && distance > 3000.0) {
                remote.far = true;
            } else if (remote.far && distance < 2900.0) {
                remote.far = false;
                connection_->send(net::id(net::Package::state_request), net::encode_state_request(2, id));
                std::cout << trf("net: train %u is near again (%d m): its look asked for", id, static_cast<int>(distance)) << std::endl;
            }
        }
    }
    if (!started_) {
        started_ = true;
        std::size_t junctions = 0;
        for (const auto& j : snapshot_.junctions) junctions += net::set_junction(network, j) ? 1 : 0;
        // The track retarders as the dispatchers set them.
        if (auto* retarders = network.retarders()) {
            for (const auto& raw : snapshot_.other) {
                if (raw.id != P(net::Package::track_object_value)) continue;
                if (const auto v = net::decode_track_object_value(raw.body)) retarders->set(v->object, v->index, v->value);
            }
        }
        // The line as the server keeps it (the console's "Электроснабжение").
        auto& line = trains.electrification();
        for (const auto& s : snapshot_.substations) line.set_substation(s.id, (s.flags & 1u) != 0, s.voltage);
        for (const auto& p : snapshot_.phases) line.set_phase_voltages(p.id, p.voltages);
        for (const auto& s : snapshot_.sections) line.set_section_source(s.section, s.source);
        for (const auto& p : snapshot_.pieces) line.set_piece_supply(p.node, p.piece, p.source);
        if (!snapshot_.substations.empty()) {
            std::cout << trf("net: line: %zu substations, %zu section sources, %zu pieces of track from the server", snapshot_.substations.size(),
                             snapshot_.sections.size(), snapshot_.pieces.size())
                      << std::endl;
        }
        waiting_heads_ = snapshot_.signals;
        std::size_t placed = 0;
        std::uint64_t own = 0;
        // Our trains first; the first is driven: placing it clears the track.
        for (const auto& train : snapshot_.trains) {
            if (!train.mine()) continue;
            auto& o = owned_[train.id];
            o.record = train;
            if (!train.pos) {
                std::cout << trf("net: our train %u is off the track", train.id) << std::endl;
                continue;
            }
            if (own != 0) {
                if (place_owned(train.id, o, network, trains, false)) {
                    resume_speed(o, trains);
                    ++placed;
                }
                continue;
            }
            std::string why;
            const auto front = net::train_front(network, train, &why);
            if (!front) {
                std::cout << trf("net: our train %u: %s", train.id, why.c_str()) << std::endl;
                continue;
            }
            // Its DLLs start as the server keeps the train: "Холодный" cold,
            // "Включен" on, "Движется" running.
            trains.set_start_state(train.state == 0 ? 0 : train.state == 1 ? 1 : -1);
            if (const auto error = trains.place_driven(placed_train(o.record, *front, trains, record_keys_but(o.record))); !error.empty()) {
                std::cout << trf("net: our train %u: %s", train.id, error.c_str()) << std::endl;
                continue;
            }
            if (const auto* driven = trains.train()) {
                o.train = driven->id();
                trains.set_unit_start_state(o.train, train.state == 0 ? 0 : train.state == 1 ? 1 : -1);
                trains.set_category(o.train, category_of(train.subtype));
                trains.share_sound(o.train, true);
                trains.set_boardable(o.train, true);
                own = o.train;
                ++placed;
                std::cout << trf("net: train %u \"%s\" is ours: driven here, %zu cars", train.id, net::train_name(train).c_str(), train.cars.size())
                          << std::endl;
                put_back_state(train.id, trains);
                apply_record_cargo(train.cargo, trains);
                resume_speed(o, trains);
            }
        }
        for (const auto& train : snapshot_.trains) {
            if (owned_.contains(train.id)) continue;
            auto& remote = remotes_[train.id];
            remote.record = train;
            remote.record.pos.reset();
            const auto first = train.cars.empty() ? std::string(tr("none")) : net::to_utf8(train.cars.front().file);
            std::cout << trf("net: train %u \"%s\": kind %u, %zu cars (%s first)", train.id, net::train_name(train).c_str(),
                             static_cast<unsigned>(train.kind), train.cars.size(), first.c_str());
            if (train.mine()) std::cout << tr(", ours");
            if (train.pos) {
                const double offset = train.pos->offset;
                std::cout << (train.pos->forward() ? trf(", rear at node %u offset %g along", train.pos->node, offset)
                                                   : trf(", rear at node %u offset %g against", train.pos->node, offset));
            }
            std::cout << std::endl;
            if (train.pos) {
                position(remote, *train.pos, network, trains, t);
                if (train.stands) remote.motion.stand(t);
                placed += remote.train != 0 ? 1 : 0;
            }
        }
        // The camera goes to the train the server gave us.
        if (own != 0) trains.follow_train(own);
        // No train of ours (none given yet): free by the first train, not
        // riding with it as if it were ours; the train comes with 0x4601.
        if (own == 0 && !console_) trains.look_once_then_free();
        std::cout << trf("net: %zu of %zu junctions set, %zu of %zu trains on the track", junctions, snapshot_.junctions.size(), placed,
                         snapshot_.trains.size())
                  << std::endl;
        for (const auto& package : std::exchange(early_, {})) apply(package, network, signals, trains, t);
    }
    if (signals && !heads_) {
        heads_.emplace(*signals);
        std::size_t applied = 0;
        for (const auto& head : waiting_heads_) applied += heads_->apply(*signals, head) ? 1 : 0;
        std::cout << trf("net: %zu of %zu signal heads set", applied, waiting_heads_.size()) << std::endl;
        waiting_heads_.clear();
    }
    // Our couplings and cuts of the last step first, while the trains taken
    // in are still known by their place here: move_trains forgets a remote
    // train that is no longer on the track, and the coupling went unsent
    // (the server and its consoles kept the other train and dropped every
    // position of ours with the cars taken in; testers 2026-11-15).
    send_couplings(trains);
    // The switches our trains set as they run (a run-through, back to
    // MainRoute behind the tail): ours to set and to tell the server, as
    // rts1.exe does (0x460A, 0x4CBFC4); the others' trains are their
    // owners' (the server tells us).
    const auto wanted = network.take_wanted_switches();
    std::set<std::uint32_t> under_others;
    if (!wanted.empty()) {
        for (const auto& [_, remote] : remotes_) {
            if (remote.train == 0) continue;
            if (const auto* train = trains.find_train(remote.train))
                for (const auto j : net::junctions_under(network, *train)) under_others.insert(j);
        }
    }
    junction_clock_ = t;
    for (const auto& w : wanted) {
        // Only a run-through is asked for. A switch the train has passed
        // stays where it was set, as rts1.exe (it reports only the junctions
        // its trains run through, docs/reverse/track.md) and as the
        // interlocking. Asking for it back to MainRoute behind the tail was
        // the single player's reservations' way; the server refused it near
        // other trains and the switches went different ways (2026-11-29).
        if (!w.run_through) continue;
        std::optional<std::uint32_t> server_train;
        for (const auto& [sid, o] : owned_)
            if (o.train != 0 && o.train == w.owner) server_train = sid;
        const bool ours = server_train.has_value();
        if (!ours || console_) continue;
        // The server refused it a moment ago: its branch stands.
        if (const auto refused = refused_junctions_.find(w.node); refused != refused_junctions_.end()) {
            if (t < refused->second) continue;
            refused_junctions_.erase(refused);
        }
        // Not under another player's train, nor just in front of it.
        if (under_others.contains(w.node)) continue;
        auto* state = network.junction(w.node);
        if (!state || state->selected == w.branch) continue;
        // With the dispatcher's route held for it the switches are the
        // route's: asked, and thrown here only when the server says so
        // (2026-11-28: thrown here at once, a refused one turned the
        // signals' chain for a moment, the КЛУБ reading КЖ).
        const bool routed = routes_.contains(*server_train);
        if (!routed) state->selected = w.branch;
        if (const auto asked = asked_junctions_.find(w.node); asked != asked_junctions_.end() && asked->second.first == w.branch) {
            if (t - asked->second.second < 1.0) continue; // asked a moment ago, its answer on the way
            // No answer in a second: a server before 0.52.0 answers a
            // refusal at once but tells only the others when it agrees, so
            // the silence is a yes (a late refusal still counts: the ask is
            // kept till the junction's next package).
            if (routed) {
                state->selected = w.branch;
                continue;
            }
        }
        request_junction(w.node, w.branch);
        asked_junctions_[w.node] = {w.branch, t};
    }
    // Switches thrown by hand on foot: the server decides.
    show_rail_codes(trains);
    for (const auto& [node, branch] : trains.take_junction_throws()) ask_junction(node, branch);
    // Another's train boarded at a door: the server lets us in (stage 2).
    trains.set_guest_boarding(owners_server_ && !console_);
    // Pickups load only what is loaded here: another player's trains and
    // the server's traffic (PLAYER, TRAFFIC) by whoever runs them; those
    // nobody runs (STATIC, LOOSE) and ours, by us.
    {
        std::set<std::uint64_t> others;
        for (const auto& [_, r] : remotes_)
            if (r.train != 0 && (r.record.kind == 1 || r.record.kind == 2)) others.insert(r.train);
        trains.set_others_trains(std::move(others));
    }
    for (const auto& ask : trains.take_guest_asks()) {
        const auto id = server_train(ask.train);
        const auto it = remotes_.find(id);
        if (!connection_ || !id || it == remotes_.end() || ask.car >= it->second.record.cars.size()) continue;
        connection_->send(net::id(net::Package::helper),
                          net::encode_helper_note({.kind = net::HelperKind::ask, .train = id, .value = static_cast<std::uint8_t>(ask.doors_open ? 1 : 0),
                                                   .seat = it->second.record.cars[ask.car].uid}));
        std::cout << (ask.doors_open ? trf("net: asking to come aboard train %u at car %zu (its doors open)", id, ask.car + 1)
                                     : trf("net: asking to come aboard train %u at car %zu", id, ask.car + 1))
                  << std::endl;
    }
    // openRTS's own packages go to an openRTS server only: it answers this
    // (rts_server.exe leaves an id it does not know to its main thread).
    if (connection_ && !hello_sent_ && !console_) {
        hello_sent_ = true;
        connection_->send(net::id(net::Package::openrts_hello), net::encode_openrts_hello(net::openrts_player_features));
    }
    if (connection_) {
        if (const bool live = connection_->datagrams_live(); live != udp_live_) {
            udp_live_ = live;
            // Of a dispatcher's console the voice alone goes so.
            if (console_) std::cout << (live ? tr("net: the voice by UDP") : tr("net: the voice by TCP (no UDP answer)")) << std::endl;
            else std::cout << (live ? tr("net: positions by UDP") : tr("net: positions by TCP (no UDP answer)")) << std::endl;
        }
        for (const auto& package : connection_->receive()) {
            ++received_[package.id];
            apply(package, network, signals, trains, t);
        }
        if (connection_->protocol() == 2) v2_messages(t);
    }
    move_trains(network, trains, t);
    if (!handover_pending_.empty()) put_handovers(trains);
    match_stamps(t);
    show_car_works(trains, t);
    helper_streams(trains, t);
    send_driver_control(trains, t);
    if (!paused_) send_own(trains, t);
    send_states(trains, t);
    // What our electric trains drew, to the dispatchers (0x4649, every 2 s
    // window, as rts1.exe 0x5B6030).
    for (const auto& load : trains.electrification().take_closed_loads()) {
        if (!connection_ || paused_) continue;
        net::SubstationLoadReport report;
        report.substation = load.substation;
        report.phase = static_cast<std::uint16_t>(load.phase);
        report.energy = load.energy;
        report.window = load.window;
        connection_->send(net::id(net::Package::substation_load), net::encode_substation_load(report),
                          (std::uint64_t{report.substation} << 16 | report.phase) + 1);
    }
    // What came from the server, every 10 s while anything comes; the ids
    // the observer leaves are marked.
    if (t >= report_at_ && !received_.empty()) {
        report_at_ = t + 10.0;
        std::cout << tr("net: received:");
        for (const auto& [id, count] : received_) {
            const auto name = net::package_name(id);
            std::cout << ' ' << (name.empty() ? std::to_string(id) : std::string(name)) << " x" << count
                      << (not_handled_.contains(id) ? tr(" (left)") : "");
        }
        std::cout << std::endl;
        if (triggers_sent_ + values_sent_ > 0) {
            std::cout << (sound_messages_sent_ > 0 ? trf("net: sent sound: %zu triggers, %zu values in %zu train messages", triggers_sent_,
                                                         values_sent_, sound_messages_sent_)
                                                   : trf("net: sent sound: %zu triggers, %zu values", triggers_sent_, values_sent_))
                      << std::endl;
            triggers_sent_ = values_sent_ = sound_messages_sent_ = 0;
        }
        // Written to the server in these 10 s, and what waits: grows when
        // the link chokes (the newer of a key in its older one's place).
        const auto queue = connection_->queue_stats();
        if (report_written_at_ > 0.0 && t > report_written_at_) {
            std::cout << trf("net: sent %.1f packages a second", static_cast<double>(queue.written - report_written_) / (t - report_written_at_))
                      << std::endl;
        }
        report_written_ = queue.written;
        report_written_at_ = t;
        if (queue.bytes > 0) {
            std::cout << trf("net: %zu bytes in %zu packages queued to send (%llu replaced by newer ones, %llu dropped as stale so far)", queue.bytes,
                             queue.packages, static_cast<unsigned long long>(queue.replaced), static_cast<unsigned long long>(queue.expired))
                      << std::endl;
        }
        if (connection_->protocol() == 2) {
            std::cout << trf("net: protocol 2: ping %.0f ms; %zu trains' structures", connection_->round_trip_ms(), structures_.size())
                      << std::endl;
            compare_structures();
        }
        received_.clear();
        not_handled_.clear();
    }
}

// Each destination on the car here that is the server's: by the trains'
// structures, whose cars stand in the order of this game's records. Once a
// second (couplings, cuts, trains coming into view) and when told.
void NetSession::show_car_works(TrainView& trains, const double t) {
    if (!car_works_changed_ && (car_destinations_.empty() || t - car_works_shown_at_ < 1.0)) return;
    car_works_changed_ = false;
    car_works_shown_at_ = t;
    std::map<std::uint64_t, CarWorks::Work> told;
    for (const auto& [sid, s] : structures_) {
        if (!matched_.contains(sid)) continue;
        const net::SnapshotTrain* record = nullptr;
        if (const auto own = owned_.find(sid); own != owned_.end()) record = &own->second.record;
        else if (const auto remote = remotes_.find(sid); remote != remotes_.end()) record = &remote->second.record;
        if (!record) continue;
        for (std::size_t i = 0; i < s.cars.size() && i < record->cars.size(); ++i) {
            const auto it = car_destinations_.find(net::v2::value(s.cars[i].id));
            if (it == car_destinations_.end() || record->cars[i].key == 0) continue;
            CarWorks::Work work{.action = it->second.action, .by_hand = it->second.by_hand};
            if (const auto place = work_places_.find(it->second.place); place != work_places_.end()) {
                work.name = place->second.name;
                work.tracks = place->second.tracks;
                work.purpose = place->second.purpose;
            } else if (work.action != 0) {
                continue;
            }
            told[record->cars[i].key] = std::move(work);
        }
    }
    trains.car_works().tell(std::move(told));
}

// Which structure version our cars of each train match (net.md, "Stamped
// per-car packages"): the server's cars in order, by uid, against ours (a
// turn keeps each car's place, so it is not compared). A train of ours
// whose version moved on: its looks, lights, sounds, doors and views sent
// again under the new stamp (some under the old may have been dropped).
void NetSession::match_stamps(const double t) {
    for (auto it = matched_.begin(); it != matched_.end();) it = structures_.contains(it->first) ? std::next(it) : matched_.erase(it);
    for (auto it = unmatched_since_.begin(); it != unmatched_since_.end();)
        it = structures_.contains(it->first) ? std::next(it) : unmatched_since_.erase(it);
    for (const auto& [sid, s] : structures_) {
        const net::SnapshotTrain* record = nullptr;
        const auto own = owned_.find(sid);
        if (own != owned_.end() && !own->second.waiting) {
            record = &own->second.record;
        } else if (const auto remote = remotes_.find(sid); remote != remotes_.end()) {
            record = &remote->second.record;
        }
        // A train not here (not loaded, not ours): no packages about it.
        if (!record) {
            matched_.erase(sid);
            unmatched_since_.erase(sid);
            continue;
        }
        bool same = record->cars.size() == s.cars.size();
        for (std::size_t i = 0; same && i < s.cars.size(); ++i) same = record->cars[i].uid == s.cars[i].uid;
        if (!same) {
            // Not as the server's for long (a coupling or a cut on its way
            // here takes a round trip): unstamped, said once for ours.
            const auto [since, fresh] = unmatched_since_.try_emplace(sid, t);
            if (!fresh && since->second >= 0.0 && t - since->second > 3.0) {
                since->second = -1.0;
                matched_.erase(sid);
                if (own != owned_.end())
                    std::cout << trf("net: train %u: our cars are not as the server's (version %llu): its per-car packages go unstamped", sid,
                                     static_cast<unsigned long long>(s.version))
                              << std::endl;
            }
            continue;
        }
        unmatched_since_.erase(sid);
        auto& m = matched_[sid];
        if (m == s.version) continue;
        const bool moved_on = m != 0;
        m = s.version;
        if (moved_on && own != owned_.end()) {
            auto& o = own->second;
            o.lights_sent.clear();
            o.looks_sent.clear();
            o.sound_sent.clear();
            o.views_sent.clear();
            o.ends_sent.clear();
            o.doors_sent.clear();
        }
    }
}

net::v2::Stamp NetSession::stamp(const std::uint32_t train) const {
    const auto m = matched_.find(train);
    return {.train = train, .version = m == matched_.end() ? 0 : m->second};
}

std::uint64_t NetSession::local_train(const std::uint32_t server_train) const {
    if (const auto it = owned_.find(server_train); it != owned_.end() && it->second.train != 0) return it->second.train;
    if (const auto it = remotes_.find(server_train); it != remotes_.end()) return it->second.train;
    return 0;
}

bool NetSession::drives(const std::uint32_t server_train) const {
    return owned_.contains(server_train) || (help_ && help_->at_controls() && help_->train == server_train);
}

void NetSession::v2_messages(const double t) {
    using net::v2::MessageType;
    const auto number = [](const net::v2::TrainId id) { return static_cast<std::uint32_t>(net::v2::value(id)); };
    for (const auto& message : connection_->messages()) {
        switch (static_cast<MessageType>(message.type)) {
        case MessageType::train_structure:
            if (auto s = net::v2::decode_train_structure(message.body)) {
                const auto id = number(s->train);
                auto& kept = structures_[id];
                if (s->version >= kept.version) kept = std::move(*s);
                structure_asked_.erase(id);
            }
            break;
        case MessageType::train_gone:
            if (const auto gone = net::v2::decode_train_gone(message.body)) {
                const auto it = structures_.find(number(gone->train));
                if (it != structures_.end() && it->second.version <= gone->version) structures_.erase(it);
            }
            break;
        case MessageType::structure_digest:
            // Every train's version: one this game has another of (or not
            // at all) asked for again, at most every 4 s; one the digest
            // has not, dropped.
            if (const auto digest = net::v2::decode_structure_digest(message.body)) {
                net::v2::StructureAsk ask;
                std::set<std::uint32_t> listed;
                for (std::size_t i = 0; i < digest->trains.size() && i < digest->versions.size(); ++i) {
                    const auto id = number(digest->trains[i]);
                    listed.insert(id);
                    const auto it = structures_.find(id);
                    if (it != structures_.end() && it->second.version == digest->versions[i]) continue;
                    const auto asked = structure_asked_.find(id);
                    if (asked != structure_asked_.end() && t - asked->second < 4.0) continue;
                    structure_asked_[id] = t;
                    ask.trains.push_back(digest->trains[i]);
                }
                for (auto it = structures_.begin(); it != structures_.end();) it = listed.contains(it->first) ? std::next(it) : structures_.erase(it);
                if (!ask.trains.empty()) {
                    std::cout << trf("net: protocol 2: %zu trains' structures not as the server's: asked again", ask.trains.size()) << std::endl;
                    connection_->send_message(MessageType::structure_ask, net::v2::encode(ask));
                }
            }
            break;
        case MessageType::structure_refused:
            // A coupling or cut of ours the server did not make. One the
            // other driver's ask made first (or a cut since) is no news.
            if (const auto refused = net::v2::decode_structure_refused(message.body)) {
                const bool cut = refused->asked == MessageType::cut_ask;
                const auto id = number(refused->train);
                std::cout << (cut ? trf("net: the server refused the cut of our train %u: %s", id, refused->text.c_str())
                                  : trf("net: the server refused the coupling of our train %u: %s", id, refused->text.c_str()))
                          << std::endl;
                if (cut) cut_asked_.erase(id);
                using net::v2::StructureRefusal;
                if (refused->reason != StructureRefusal::changed && refused->reason != StructureRefusal::no_train) {
                    refusals_.push_back(cut ? trf("uncoupling refused by the server: %s", refused->text.c_str())
                                            : trf("coupling refused by the server: %s", refused->text.c_str()));
                    if (refusals_.size() > 4) refusals_.erase(refusals_.begin());
                }
            }
            break;
        case MessageType::tape_answer:
            if (auto answer = net::v2::decode_tape_answer(message.body); answer && tape_answers_.size() < 64) tape_answers_.push_back(std::move(*answer));
            break;
        case MessageType::signal_answer:
            if (auto answer = net::v2::decode_signal_answer(message.body)) {
                if (answer->state == net::v2::SignalAnswer::State::open) signal_reports_ = true;
                else if (signal_answers_.size() < 16) signal_answers_.push_back(std::move(*answer));
            }
            break;
        case MessageType::player_place:
            // Another player's place in the car he rides in (revision 4).
            if (const auto place = net::v2::decode_player_place(message.body); place && place->user != 0) {
                if (place->train == 0) rides_.erase(place->user);
                else rides_[place->user] = {.train = place->train, .car = place->car, .at = {place->x, place->y, place->z},
                                            .heading = place->heading, .heard = t};
            }
            break;
        case MessageType::player_body:
            // How another player's figure stands and where; none: the free camera.
            if (const auto body = net::v2::decode_player_body(message.body); body && body->user != 0) {
                if (body->stance == net::v2::PlayerBody::Stance::none) figures_.erase(body->user);
                else figures_[body->user].told(*body, t);
            }
            break;
        case MessageType::radio_call:
            // Another's call (the chat window rings and shows it), or ours
            // back with how many it reached.
            if (auto call = net::v2::decode_radio_call(message.body)) {
                const char* const on = call->channel == net::RadioChannel::station ? tr(", the station channel") : "";
                if (call->echo) std::cout << trf("net: our radio call reached %u", static_cast<unsigned>(call->heard)) << on << std::endl;
                else std::cout << trf("net: radio call from %s", call->nick.c_str()) << on << std::endl;
                radio_calls_.emplace_back(t, std::move(*call));
                if (radio_calls_.size() > 20) radio_calls_.erase(radio_calls_.begin());
            }
            break;
        case MessageType::car_destinations:
            if (auto told = net::v2::decode_car_destinations(message.body)) {
                if (told->whole) {
                    work_places_.clear();
                    car_destinations_.clear();
                    for (auto& place : told->places) work_places_[place.id] = std::move(place);
                }
                for (const auto& car : told->cars) {
                    if (car.action == 0 && !car.by_hand) car_destinations_.erase(net::v2::value(car.car));
                    else car_destinations_[net::v2::value(car.car)] = car;
                }
                car_works_changed_ = true;
            }
            break;
        case MessageType::level_crossings:
            if (auto told = net::v2::decode_level_crossings(message.body)) {
                if (told->whole) {
                    crossing_items_.clear();
                    level_crossings_.clear();
                    std::cout << trf("net: the server's interlocking closes and opens %zu level crossings", told->crossings.size()) << std::endl;
                }
                for (auto& crossing : told->crossings) {
                    if (told->whole) crossing_items_[crossing.id] = std::move(crossing.items);
                    if (const auto it = crossing_items_.find(crossing.id); it != crossing_items_.end())
                        for (const auto item : it->second) level_crossings_[item] = static_cast<simulation::CrossingState>(crossing.state);
                }
            }
            break;
        case MessageType::rail_codes:
            if (const auto told = net::v2::decode_rail_codes(message.body)) {
                if (told->whole) rail_codes_.clear();
                ++rail_codes_time_;
                const auto end = [](const net::v2::RailCodeAt& at) {
                    return simulation::RailCode{.given = at.given, .code = static_cast<simulation::TrackCode>(at.code), .border = static_cast<float>(at.border)};
                };
                for (const auto& train : told->trains) {
                    if (!train.front.given && !train.rear.given) rail_codes_.erase(number(train.train));
                    else rail_codes_[number(train.train)] = {.codes = {.front = end(train.front), .rear = end(train.rear)}, .time = rail_codes_time_};
                }
            }
            break;
        case MessageType::stores:
            if (auto told = net::v2::decode_stores(message.body)) {
                if (told->whole) stores_.clear();
                for (const auto& store : told->stores) stores_[{store.tile_x, store.tile_z, store.uid}] = static_cast<float>(store.share) / 1000.0f;
                stores_changed_ = true;
            }
            break;
        case MessageType::works:
            if (auto told = net::v2::decode_works(message.body)) {
                if (told->whole) works_.clear();
                works_.push_back(std::move(*told));
            }
            break;
        case MessageType::mod_event:
        case MessageType::mod_event_latest:
        case MessageType::mod_list:
        case MessageType::mod_part:
        case MessageType::form_open:
        case MessageType::form_model:
        case MessageType::form_close:
        case MessageType::world_objects:
            // The script mods' (game_mods.cpp takes them each frame); at
            // most 64 MB waiting (no game window taking them).
            if (mods_in_bytes_ + message.body.size() > (64u << 20) || mods_in_.size() >= 65536) {
                if (!std::exchange(mods_in_full_told_, true)) std::cout << tr("net: the script mods' messages are not taken; those that come now are left") << std::endl;
                break;
            }
            mods_in_bytes_ += message.body.size();
            mods_in_.emplace_back(message.type, net::Bytes(message.body.begin(), message.body.end()));
            break;
        default:
            // The interlocking's, for a console's АРМ window (arm_console.cpp takes them each
            // frame once it has joined the line; none come before): at most 64 MB waiting.
            if (console_ && net::v2::is_signalling(message.type) && signalling_in_bytes_ <= (64u << 20))
                if (auto text = net::v2::decode_signalling(message.body)) {
                    signalling_in_bytes_ += text->size();
                    signalling_in_.emplace_back(message.type, std::move(*text));
                }
            break;
        }
    }
    if (const auto bye = connection_->bye(); bye && !bye_told_) {
        // Told once: the server_down that follows ends the game.
        bye_told_ = true;
        {
            std::cout << trf("net: the server said goodbye (%u)%s%s", static_cast<unsigned>(bye->reason), bye->text.empty() ? "" : ": ",
                             bye->text.c_str())
                      << std::endl;
        }
    }
}

// The server's cars of each train beside this game's (the trains it drives
// and sees): a train that differs at two reports in a row told once. Until
// step 3 of docs/net-protocol-v2.md the clients still change the trains'
// cars themselves, so this is the check that they agree.
void NetSession::compare_structures() {
    std::set<std::uint32_t> differs;
    const auto check = [&](const std::uint32_t id, const net::SnapshotTrain& record) {
        const auto it = structures_.find(id);
        if (it == structures_.end()) return;
        const auto& cars = it->second.cars;
        bool same = cars.size() == record.cars.size();
        bool reversed = same;
        for (std::size_t i = 0; same && i < cars.size(); ++i) same = cars[i].uid == record.cars[i].uid;
        for (std::size_t i = 0; reversed && i < cars.size(); ++i) reversed = cars[i].uid == record.cars[cars.size() - 1 - i].uid;
        if (same || reversed) return;
        differs.insert(id);
        if (structure_differed_.contains(id) && structure_told_.insert(id).second) {
            std::cout << trf("net: protocol 2: train %u has %zu cars on the server, %zu here", id, cars.size(), record.cars.size()) << std::endl;
        }
    };
    for (const auto& [id, remote] : remotes_) check(id, remote.record);
    for (const auto& [id, own] : owned_) check(id, own.record);
    for (auto it = structure_told_.begin(); it != structure_told_.end();) it = differs.contains(*it) ? std::next(it) : structure_told_.erase(it);
    structure_differed_ = std::move(differs);
}

void NetSession::position(Remote& remote, const net::TrainPos& pos, simulation::TrackNetwork& network, TrainView& trains,
                          const double now, const Timed* timed) {
    if (pos.cars.size() != remote.record.cars.size()) {
        // RTS drops it too (the car count must match, 0x4C3DE0): a coupling
        // or a split the observer does not repeat yet.
        if (!remote.warned) {
            remote.warned = true;
            std::cout << trf("net: train %u now has %zu cars, not %zu: left where it was", remote.record.id, pos.cars.size(),
                             remote.record.cars.size())
                      << std::endl;
        }
        return;
    }
    // The record with this place in it, for its front end; the one before
    // back in when this one is not to stay. (The whole record was copied,
    // its cars' names too: thirty trains' twenty times a second.)
    auto before = std::exchange(remote.record.pos, pos);
    std::string why;
    const auto front = net::train_front(network, remote.record, &why);
    if (!front || (timed && timed->late)) remote.record.pos = std::move(before);
    if (!front) {
        std::cout << trf("net: train %u: %s", remote.record.id, why.c_str()) << std::endl;
        return;
    }
    if (remote.train == 0) {
        std::string error;
        auto placed = placed_train(remote.record, *front, trains, record_keys_but(remote.record));
        // Another's train: a car whose files are not here stands in as a
        // dark box of its size (testers 2026-12-05: the ДСП saw no train
        // whose locomotive he lacked).
        for (const auto& car : remote.record.cars) placed.stand_ins.push_back({car.width, car.height, car.length, car.mass});
        remote.train = trains.add_remote(placed, &error);
        if (remote.train == 0) {
            std::cout << trf("net: train %u (%s) does not fit: %s", remote.record.id, net::train_name(remote.record).c_str(), error.c_str())
                      << std::endl;
            return;
        }
        remote.motion = {};
        trains.set_category(remote.train, category_of(remote.record.subtype));
        apply_record_cargo(remote.record.cargo, trains);
        // Its lights, sound and look come from its owner on request, as
        // rts1.exe asks when it loads another player's train (0x4D0228).
        if (connection_) {
            connection_->send(net::id(net::Package::state_request), net::encode_state_request(2, remote.record.id));
        }
    }
    if (timed) {
        remote.motion.add_timed(network, timed->time, *front, pos.speed, timed->acceleration);
        // Two package intervals and a half (0.1 s by TCP, 0.05 by UDP; up
        // to a third more at the sender's frame rate), how late they come
        // lately, a frame or two: the place drawn has a sample after the
        // next, whose place gives the curve its speed there
        // (RemoteMotion::tangent), so a new one never bends it under him.
        const double interval = 2.5 * std::clamp(remote.fast.interval, 0.05, 0.1);
        remote.motion.set_timed_delay(std::clamp(interval + remote.fast.late + 0.03, interval, 1.0));
        return;
    }
    if (now - remote.fast_heard < 2.0) return; // the timed ones move it
    remote.motion.add(network, now, *front, pos.speed);
}

void NetSession::apply(const net::ReceivedPackage& package, simulation::TrackNetwork& network,
                       simulation::SignalSystem* signals, TrainView& trains, const double now) {
    const net::ByteView body = package.body;
    switch (package.id) {
    case P(net::Package::time):
        if (const auto time = net::decode_time(body)) time_of_day_ = *time;
        return;
    case P(net::Package::junction):
        if (const auto j = net::decode_junction(body)) {
            // The answer to ours: another branch is a refusal.
            if (const auto asked = asked_junctions_.find(j->node()); asked != asked_junctions_.end()) {
                if (asked->second.first != j->branch && junction_clock_ - asked->second.second < 5.0) {
                    refused_junctions_[j->node()] = junction_clock_ + 5.0;
                    std::cout << trf("net: junction %u to %u refused: it stays at %u", j->node(), asked->second.first, j->branch) << std::endl;
                }
                asked_junctions_.erase(asked);
            }
            if (!net::set_junction(network, *j)) std::cout << trf("net: junction %u branch %u does not fit", j->node(), j->branch) << std::endl;
        }
        return;
    case P(net::Package::signal_head):
        if (const auto head = net::decode_signal_head(body)) {
            if (heads_ && signals) {
                if (!heads_->apply(*signals, *head)) std::cout << trf("net: signal item %u has no head", head->item) << std::endl;
            } else {
                waiting_heads_.push_back(*head);
            }
        }
        return;
    case P(net::Package::train_add):
        if (auto train = net::decode_train_add(body)) {
            if (const auto it = owned_.find(train->id); it != owned_.end()) {
                // Ours, sent again: keep it, take what the server says it is.
                const auto pos = it->second.record.pos;
                it->second.record = std::move(*train);
                if (!it->second.record.pos) it->second.record.pos = pos;
                return;
            }
            auto& remote = remotes_[train->id];
            if (help_ && help_->train == train->id && helping_view_) out_of_cab_for_now(trains);
            if (remote.train != 0) trains.remove_train(remote.train);
            remote = {};
            remote.record = std::move(*train);
            std::cout << trf("net: new train %u (%s, %zu cars)", remote.record.id, net::train_name(remote.record).c_str(), remote.record.cars.size())
                      << std::endl;
        }
        return;
    case P(net::Package::train_pos):
    case P(net::Package::train_pos_forced):
        if (const auto update = net::decode_train_pos(body); update && owned_.contains(update->train)) {
            auto& own = owned_[update->train];
            // Off the track: where the server puts it back (0x4603, then
            // 0x4606 puts it in play, rts1.exe 0x4C3DE0).
            if (own.train == 0) {
                own.back_at = update->pos;
                return;
            }
            // On it: a client keeps its own position, except a forced one
            // (rts1.exe takes 0x462F for its own trains, 0x4603 not).
            if (package.id != P(net::Package::train_pos_forced)) return;
            auto* train = trains.find_train(own.train);
            if (!train) return;
            auto record = own.record;
            record.pos = update->pos;
            std::string why;
            if (const auto front = net::train_front(network, record, &why)) {
                train->place(network, front->node, front->offset, front->forward, &why);
                std::cout << trf("net: the server put our train at node %u", front->node) << std::endl;
            } else {
                std::cout << trf("net: the server's place for our train: %s", why.c_str()) << std::endl;
            }
            return;
        }
        if (const auto update = net::decode_train_pos(body)) {
            const auto it = remotes_.find(update->train);
            if (it != remotes_.end()) position(it->second, update->pos, network, trains, now);
        }
        return;
    case P(net::Package::train_speed): {
        // A TRAFFIC train's speeds as a console set them (the server sends
        // them on, as RTS's): its engines' throttle here goes by them.
        net::WireReader r(body);
        const auto train = r.u32();
        (void)r.f32();
        const auto top = r.f32();
        const auto acceleration = r.f32();
        (void)r.f32();
        if (!r.ok()) return;
        if (const auto it = remotes_.find(train); it != remotes_.end()) {
            it->second.traffic_top = top;
            it->second.traffic_acceleration = acceleration;
        }
        return;
    }
    case P(net::Package::openrts_udp_offer):
        // The server's positions by UDP (experimental): hello with its token.
        if (const auto offer = net::decode_openrts_udp_offer(body); offer && connection_) {
            const bool open = connection_->open_datagrams(offer->token, offer->port);
            const auto port = static_cast<unsigned>(offer->port);
            std::cout << (open ? trf("net: the server offers positions by UDP on port %u: trying", port)
                               : trf("net: the server offers positions by UDP on port %u: no UDP socket", port))
                      << std::endl;
        }
        return;
    case P(net::Package::openrts_train_motion):
        if (const auto m = net::decode_openrts_motion(body); m && !owned_.contains(m->train)) {
            const auto it = remotes_.find(m->train);
            if (it == remotes_.end() || it->second.record.cars.empty()) return;
            auto& remote = it->second;
            auto& c = remote.fast;
            net::TrainPos pos = remote.record.pos ? *remote.record.pos : net::TrainPos{};
            if (pos.cars.size() != remote.record.cars.size()) pos.cars.resize(remote.record.cars.size());
            pos.node = m->node;
            pos.offset = m->offset;
            pos.direction = m->direction;
            pos.speed = m->speed;
            pos.acceleration = m->acceleration;
            // Revision 3, the one clock: the server's time of the place, on
            // ours by the pongs' offset; every train on one time line.
            if (m->server_us != 0 && shared_clock_.ready) {
                const auto start_us = std::chrono::duration_cast<std::chrono::microseconds>(start_.time_since_epoch()).count();
                const double at = static_cast<double>(static_cast<std::int64_t>(m->server_us) - shared_clock_.offset_us - start_us) / 1e6;
                const bool going = c.set && c.shared && now - remote.fast_heard <= 10.0;
                if (going && at <= c.sent) {
                    // By UDP one may come after a later one, or twice.
                    if (at == c.sent || !remote.record.pos) return;
                    const Timed timed{.time = at, .acceleration = m->acceleration, .late = true};
                    position(remote, pos, network, trains, now, &timed);
                    return;
                }
                if (!going) {
                    c = {};
                    c.set = true;
                    c.shared = true;
                    c.first_at = now;
                    c.late = (std::max)(0.0, now - at);
                } else {
                    const double gap = at - c.sent;
                    if (gap > 0.02 && gap < 0.5) c.interval += (gap - c.interval) * 0.1;
                    // How late they come: the way's delay and its jitter (up
                    // at once, down slowly, as below); a joiner's backlog,
                    // taken in the frame of the first, by its newest.
                    c.late = now == c.first_at ? (std::max)(0.0, now - at) : (std::max)(c.late * 0.995, now - at);
                }
                if (static const bool trace = std::getenv("OPENRTS_NET_TRACE") != nullptr; trace)
                    std::cout << "net trace got: " << now << " train " << m->train << " at " << at << " late " << c.late << " clock error "
                              << shared_clock_.error_us / 1000.0 << " ms" << std::endl;
                c.sent = at;
                c.last_ms = m->sent_ms;
                remote.fast_heard = now;
                const Timed timed{.time = at, .acceleration = m->acceleration};
                position(remote, pos, network, trains, now, &timed);
                return;
            }
            if (c.shared) c = {}; // the server's time no more: the sender's clock from here
            // The sender's clock on ours: its time unwrapped, our time at its
            // earliest arrival (the network's least delay), how late this one is.
            const auto step = static_cast<std::int32_t>(m->sent_ms - c.last_ms);
            // By UDP one may come after a later one, or twice: the same one
            // dropped, a late one put in its place among the samples
            // (RemoteMotion::add_timed), the clock left as it is.
            if (c.set && step <= 0 && step > -2000 && now - remote.fast_heard <= 10.0) {
                if (step == 0 || !remote.record.pos) return;
                const Timed timed{.time = c.sent + step / 1000.0 + c.base, .acceleration = m->acceleration, .late = true};
                position(remote, pos, network, trains, now, &timed);
                return;
            }
            if (!c.set || step < -2000 || step > 60000 || now - remote.fast_heard > 10.0) {
                c = {};
                c.set = true;
                c.sent = m->sent_ms / 1000.0;
                c.least = c.base = now - c.sent;
            } else {
                const double gap = (std::max)(step / 1000.0, 0.0);
                // The sender's interval: 0.1 s by TCP, 0.05 by UDP.
                if (gap > 0.02 && gap < 0.5) c.interval += (gap - c.interval) * 0.1;
                c.sent += step / 1000.0;
                c.least = (std::min)(c.least + 0.0001 * gap, now - c.sent);
                c.base += std::clamp(c.least - c.base, -0.002 * gap, 0.002 * gap);
                // Up at once, down slowly (halved in some 14 s): the delay
                // drawn behind moves seldom.
                c.late = (std::max)(c.late * 0.995, now - c.sent - c.base);
            }
            c.last_ms = m->sent_ms;
            remote.fast_heard = now;
            const Timed timed{.time = c.sent + c.base, .acceleration = m->acceleration};
            position(remote, pos, network, trains, now, &timed);
        }
        return;
    case P(net::Package::train_stands):
        if (const auto train = net::decode_train_id(body)) {
            if (const auto mine = owned_.find(*train); mine != owned_.end()) {
                auto& own = mine->second;
                if (own.train != 0 || !own.back_at) return;
                own.record.pos = std::exchange(own.back_at, std::nullopt);
                // Back in play; the player takes it when he has no train.
                if (place_owned(*train, own, network, trains, driven_id(trains) == 0)) {
                    std::cout << trf("net: our train %u is back on the track", *train) << std::endl;
                }
                return;
            }
            const auto it = remotes_.find(*train);
            if (it != remotes_.end()) it->second.motion.stand(now);
        }
        return;
    case P(net::Package::train_remove):
        if (const auto remove = net::decode_train_remove(body)) {
            if (const auto mine = owned_.find(remove->train); mine != owned_.end()) {
                // Ours: off the track (the player let out if he drove it),
                // kept to be put back; or deleted.
                take_off(remove->train, mine->second, trains);
                std::cout << (remove->remove ? trf("net: our train %u deleted", remove->train)
                                             : trf("net: our train %u taken off the track: kept to be put back", remove->train))
                          << std::endl;
                if (remove->remove) {
                    // Deleted on the server: its cars are gone for good.
                    trains.release_cars(record_keys(mine->second.record));
                    owned_.erase(mine);
                }
                return;
            }
            const auto it = remotes_.find(remove->train);
            if (it == remotes_.end()) return;
            if (help_ && help_->train == remove->train && helping_view_) out_of_cab_for_now(trains);
            if (it->second.train != 0) trains.remove_train(it->second.train);
            it->second.train = 0;
            it->second.motion = {};
            std::cout << (remove->remove ? trf("net: train %u deleted", remove->train) : trf("net: train %u taken off the track", remove->train))
                      << std::endl;
            if (remove->remove) {
                trains.release_cars(record_keys(it->second.record));
                remotes_.erase(it);
            }
        }
        return;
    case P(net::Package::train_info):
        if (const auto info = net::decode_train_info(body)) {
            if (const auto mine = owned_.find(info->train); mine != owned_.end()) {
                auto& r = mine->second.record;
                r.kind = info->kind;
                r.subtype = info->subtype;
                r.state = info->state;
                if (mine->second.train != 0) trains.set_category(mine->second.train, category_of(info->subtype));
            }
            const auto it = remotes_.find(info->train);
            if (it != remotes_.end()) {
                auto& r = it->second.record;
                r.kind = info->kind;
                r.subtype = info->subtype;
                r.state = info->state;
                if (it->second.train != 0) trains.set_category(it->second.train, category_of(info->subtype));
            }
        }
        return;
    case P(net::Package::train_assign):
        if (const auto a = net::decode_train_assign(body)) assigned(*a, network, trains, now);
        return;
    case P(net::Package::car_light):
        if (const auto light = net::decode_car_light(body)) {
            const auto it = remotes_.find(light->train);
            if (it != remotes_.end() && it->second.train != 0) {
                trains.set_remote_light(it->second.train, light->car, light->light, light->lit);
            }
        }
        return;
    case P(net::Package::openrts_car_view):
        if (const auto view = net::decode_openrts_car_view(body)) {
            const auto it = remotes_.find(view->train);
            if (it != remotes_.end() && it->second.train != 0) {
                if (views_heard_.insert(view->train).second)
                    std::cout << trf("net: train %u: its lights and sounds as a whole (openrts_car_view)", view->train) << std::endl;
                trains.set_remote_view(it->second.train, view->car, view->lights, view->streams, view->whole);
                if (view->pipe_ends) trains.set_remote_pipe_ends(it->second.train, view->car, *view->pipe_ends);
            }
        }
        return;
    case P(net::Package::sound_trigger):
        if (const auto t = net::decode_sound_trigger(body); t && t->slot == 3) {
            const auto it = remotes_.find(t->train);
            if (it != remotes_.end() && it->second.train != 0) trains.remote_sound_trigger(it->second.train, t->car, t->code);
        }
        return;
    case P(net::Package::sound_state):
        if (const auto s = net::decode_sound_state(body); s && s->values.slot == 3) {
            const auto it = remotes_.find(s->values.train);
            if (it != remotes_.end() && it->second.train != 0) {
                trains.set_remote_sound(it->second.train, s->values.car, s->values.vars);
                std::vector<std::uint32_t> current;
                for (const auto& stream : s->streams) current.push_back(stream.current);
                trains.restore_remote_sound(it->second.train, s->values.car, current);
            }
        }
        return;
    case P(net::Package::sound_values):
        if (const auto v = net::decode_sound_values(body); v && v->slot == 3) {
            const auto it = remotes_.find(v->train);
            if (it != remotes_.end() && it->second.train != 0) trains.set_remote_sound(it->second.train, v->car, v->vars);
        }
        return;
    case P(net::Package::car_cargo):
        apply_cargo(body, trains);
        return;
    case P(net::Package::openrts_car_action):
        if (const auto a = net::decode_openrts_car_action(body)) {
            // An uncoupling another player asked for: made by the train's
            // own openRTS only, as its own cut (to the server from there);
            // the others' views wait for the server's cut.
            if (a->coupling && a->item == 1) {
                const auto own = owned_.find(a->train);
                if (own == owned_.end() || own->second.train == 0 || own->second.waiting) return;
                std::cout << trf("net: another player uncouples our train %u at car %u", a->train, a->car + 1) << std::endl;
            }
            if (const auto view = view_train(a->train)) {
                trains.apply_car_action({.train = view, .car = a->car, .coupling = a->coupling, .front = a->front, .item = static_cast<int>(a->item)});
                std::cout << trf("net: train %u car %u: menu item %u from another player", a->train, a->car + 1, a->item) << std::endl;
            }
        }
        return;
    case P(net::Package::openrts_cab_doors):
        if (const auto d = net::decode_openrts_cab_doors(body)) {
            const std::uint32_t on = help_ ? help_->train : driven_id(trains);
            if (on != 0 && d->train == on) {
                // Standing in that car's cab: only a cab like it (its doors
                // and windows as many). Another locomotive's cab told under
                // our train's number (the server's old one, given anew) and
                // ours told back flapped the doors (testers 2026-12-05).
                for (const auto& own : trains.cab_doors())
                    if (own.car == d->car && (own.open.size() != d->open.size() || (d->has_windows && own.windows.size() != d->windows.size())))
                        return;
                trains.set_cab_doors(d->car, d->open, d->has_windows ? &d->windows : nullptr);
                // Not told back: as it now stands here.
                auto& seen = cab_doors_seen_[d->car];
                seen = d->open;
                if (d->has_windows) cab_windows_seen_[d->car] = d->windows;
            }
        }
        return;
    case P(net::Package::openrts_doors):
        if (const auto d = net::decode_openrts_doors(body)) {
            if (const auto it = remotes_.find(d->train); it != remotes_.end() && it->second.train != 0)
                trains.set_remote_doors(it->second.train, d->groups);
        }
        return;
    // The server wants a train's own state now (a train lifted off the track,
    // 2026-12-12): sent with the next frame's, not in up to 30 s.
    case P(net::Package::openrts_state_ask): {
        net::WireReader r(body);
        const auto train = r.u32();
        if (const auto it = owned_.find(train); r.ok() && it != owned_.end()) {
            it->second.next_state = 0.0;
            std::cout << trf("net: train %u: the server asked for its state now", train) << std::endl;
        }
        return;
    }
    case P(net::Package::openrts_train_state):
        if (const auto part = net::decode_train_state(body); part && part->parts <= 64) {
            auto& parts = state_parts_[part->train];
            if (part->part == 0) parts.assign(part->parts, {});
            if (parts.size() != part->parts) return;
            parts[part->part] = part->bytes;
            if (part->part + 1u != part->parts) return;
            net::Bytes packed;
            for (const auto& p : parts) packed.insert(packed.end(), p.begin(), p.end());
            state_parts_.erase(part->train);
            if (packed.size() < 4) return;
            std::uint32_t size = 0;
            std::memcpy(&size, packed.data(), 4);
            if (size > (64u << 20)) return;
            std::string text(size, '\0');
            uLongf length = size;
            if (uncompress(reinterpret_cast<Bytef*>(text.data()), &length, packed.data() + 4, static_cast<uLong>(packed.size() - 4)) != Z_OK || length != size)
                return;
            std::cout << trf("net: train %u: its state from the server (%u bytes)", part->train, size) << std::endl;
            pending_states_[part->train] = std::move(text);
            put_back_state(part->train, trains);
        }
        return;
    case P(net::Package::derail):
        if (const auto d = net::decode_derail(body)) {
            if (const auto it = remotes_.find(d->train); it != remotes_.end() && it->second.train != 0) {
                std::vector<std::array<float, 3>> rolls;
                for (const auto& c : d->cars) rolls.push_back({static_cast<float>(c.car), c.tip, c.tip_rest});
                trains.set_remote_derail(it->second.train, d->derailed, rolls);
                const auto off = std::count(d->derailed.begin(), d->derailed.end(), std::uint8_t{1});
                std::cout << trf("net: train %u: %lld cars derailed", d->train, static_cast<long long>(off)) << std::endl;
            }
        }
        return;
    case P(net::Package::car_state):
        if (const auto look = net::decode_car_state(body)) {
            const auto it = remotes_.find(look->train);
            if (it != remotes_.end() && it->second.train != 0) {
                trains.set_remote_look(it->second.train, look->car, look->pantographs, look->running);
                auto& seen = it->second.pantographs;
                if (look->car >= seen.size()) seen.resize(look->car + 1, 0xFF);
                if (seen[look->car] != look->pantographs) {
                    seen[look->car] = look->pantographs;
                    std::cout << trf("net: train %u car %u: pantographs 0x%x, kind %d, flags 0x%x", look->train, look->car,
                                     static_cast<unsigned>(look->pantographs), static_cast<int>(look->kind), look->flags)
                              << std::endl;
                }
            }
        }
        return;
    case P(net::Package::state_request): {
        // Another client loads our train and asks for its look (mode 2).
        net::WireReader r(body);
        const auto mode = r.u32();
        const auto train = r.u32();
        if (const auto mine = owned_.find(train); r.ok() && mode == 2 && mine != owned_.end() && mine->second.train != 0) {
            send_look(train, mine->second, trains, true);
            send_view(train, mine->second, trains, this->now(), true);
            // Every car's exterior sound as a whole (rts1.exe 0x4CE290).
            const auto sound = trains.sound_state_of(mine->second.train);
            for (std::size_t car = 0; car < sound.size() && connection_; ++car) {
                net::SoundState state;
                state.values.train = train;
                state.values.car = static_cast<std::uint32_t>(car);
                state.values.vars = sound[car].vars;
                state.values.travelled = sound[car].travelled;
                for (const auto& s : sound[car].streams) {
                    net::SoundStreamState stream;
                    stream.current = s.current;
                    stream.volume = s.volume;
                    stream.triggers.assign(s.triggers, 0u);
                    if (s.current > 0 && s.current <= s.triggers) stream.triggers[s.current - 1] = 1u;
                    state.streams.push_back(std::move(stream));
                }
                connection_->send(net::id(net::Package::sound_state), net::encode_sound_state(state), 0, stamp(train));
            }
        }
        return;
    }
    case P(net::Package::message):
        if (const auto text = net::decode_message(body)) {
            std::cout << trf("net: message: %s", net::to_utf8(*text).c_str()) << std::endl;
            console_log_.push_back(net::to_utf8(*text));
            // The player sees it in the chat and in a window (it went only
            // to the dispatcher console's log before).
            if (!console_) chat_in_.push_back({.kind = net::ChatKind::server, .dispatcher = true, .text = *text});
        }
        return;
    case P(net::Package::openrts_clock):
        if (const auto c = net::decode_openrts_clock(body)) {
            server_clock_ = *c;
            std::cout << trf("net: the server's clock x%g, season %d", static_cast<double>(c->speed), static_cast<int>(c->season)) << std::endl;
        }
        return;
    case P(net::Package::openrts_weather):
        if (const auto w = net::decode_openrts_weather(body)) {
            server_weather_ = *w;
            ++weather_serial_;
        }
        return;
    case P(net::Package::openrts_weather_effects):
        if (const auto e = net::decode_openrts_weather_effects(body)) {
            if (!server_weather_effects_ || !(*server_weather_effects_ == *e))
                std::cout << trf("net: the server's rain and snow strength %d, wind %s", static_cast<int>(e->strength),
                                 e->wind ? trf("%.1f m/s from %.0f°", static_cast<double>(e->wind_speed), static_cast<double>(e->wind_from)).c_str()
                                         : tr("the route's environment's"))
                          << std::endl;
            server_weather_effects_ = *e;
        }
        return;
    case P(net::Package::console_reply): {
        net::WireReader r(body);
        const auto text = net::to_utf8(r.text_u32());
        if (!r.ok()) return;
        // The trains lifted off the track (2026-12-12): kept, not in the log.
        if (text.rfind("lifted:\n", 0) == 0) {
            std::string error;
            lifted_ = net::read_placement(std::string_view(text).substr(8), error);
            lifted_asked_ = true;
            return;
        }
        // A placement's file, or the list: kept, a line in the log.
        if (text.rfind(net::placement_header, 0) == 0 || text.rfind("openRTS server placement 1", 0) == 0) {
            std::string error;
            const auto count = net::read_placement(text, error).size();
            placement_text_ = text;
            console_log_.push_back(trf("placement: %zu trains", count));
            return;
        }
        if (text.rfind("placements:", 0) == 0) {
            placement_names_.clear();
            std::size_t from = text.find('\n');
            while (from != std::string::npos && from + 1 < text.size()) {
                const auto end = text.find('\n', from + 1);
                auto name = text.substr(from + 1, end == std::string::npos ? std::string::npos : end - from - 1);
                while (!name.empty() && name.back() == '\r') name.pop_back();
                if (!name.empty()) placement_names_.push_back(std::move(name));
                from = end;
            }
            console_log_.push_back(trf("placements on the server: %zu", placement_names_.size()));
            return;
        }
        std::size_t from = 0;
        while (from < text.size()) {
            const auto end = text.find('\n', from);
            const auto line = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
            if (!line.empty()) console_log_.push_back(line);
            if (end == std::string::npos) break;
            from = end + 1;
        }
        if (console_log_.size() > 500) console_log_.erase(console_log_.begin(), console_log_.end() - 500);
        return;
    }
    case P(net::Package::train_names): {
        // A train's name and notes (the console's train form), to everyone.
        net::WireReader r(body);
        const auto train = r.u32();
        auto name = r.text_u32();
        auto notes = r.text_u32();
        if (!r.ok()) return;
        if (name.empty() && notes.empty()) names_.erase(train);
        else names_[train] = {std::move(name), std::move(notes)};
        return;
    }
    case P(net::Package::route_left): {
        // The distance a train's route has left (RTS sends it to everyone,
        // players too; -1: no route).
        net::WireReader r(body);
        const auto train = r.u32();
        const auto left = r.f32();
        const auto flag = r.u8();
        if (!r.ok()) return;
        if (left < 0.0f) {
            routes_.erase(train);
        } else {
            routes_[train] = {left, (flag & 1) != 0};
        }
        return;
    }
    case P(net::Package::console_state):
        if (auto state = net::decode_console_state(body)) console_state_ = std::move(*state);
        return;
    case P(net::Package::openrts_console_waiting):
        if (auto waiting = net::decode_console_waiting(body)) console_waiting_ = std::move(*waiting);
        return;
    case P(net::Package::openrts_console_releasing):
        if (auto releasing = net::decode_console_waiting(body)) console_releasing_ = std::move(*releasing);
        return;
    case P(net::Package::openrts_console_free_routes):
        if (auto free = net::decode_console_free_routes(body)) console_free_routes_ = std::move(*free);
        return;
    case P(net::Package::openrts_radio_zones):
        if (bool rectangles = false; console_) {
            if (auto zones = net::decode_radio_zones(body, &rectangles)) {
                radio_zones_ = std::move(*zones);
                radio_rectangles_ = rectangles;
            }
        }
        return;
    case P(net::Package::openrts_console_approach):
        // The approach bell: a line in the log, the bell (take_approaches).
        if (auto a = net::decode_console_approach(body); a && console_) {
            const auto signal = net::to_utf8(a->signal);
            const auto station = net::to_utf8(a->station);
            const auto where = station.empty() ? signal : station + ", " + signal;
            console_log_.push_back(a->section == 1 ? trf("Train No. %u took the block section before home signal %s",
                                                         static_cast<unsigned>(a->number), where.c_str())
                                                   : trf("Train No. %u took the block section before the signal in front of home signal %s",
                                                         static_cast<unsigned>(a->number), where.c_str()));
            approaches_.push_back(std::move(*a));
        }
        return;
    case P(net::Package::openrts_console_segment_waits):
        if (auto waits = net::decode_console_segment_waits(body)) {
            segment_waits_.clear();
            for (auto& w : *waits) segment_waits_[w.segment] = std::move(w);
        }
        return;
    case P(net::Package::openrts_console_heads):
        if (auto heads = net::decode_console_heads(body)) {
            console_heads_.clear();
            for (const auto& h : *heads) console_heads_[h.train] = h;
            // The TRAFFIC trains the server drives, after the heads (none
            // from a server before 0.67).
            console_traffic_.clear();
            for (const auto& t : net::decode_console_traffic(body)) console_traffic_[t.train] = t;
        }
        return;
    case P(net::Package::console_route_reply):
        if (auto answer = net::decode_console_route_answer(body)) route_answer_ = std::move(*answer);
        break;
    case P(net::Package::console_next_reply):
        if (auto next = net::decode_console_next(body)) {
            next_routes_ = std::move(*next);
            if (auto standing = std::exchange(next_standing_, std::nullopt)) net::take_console_standing(*next_routes_, std::move(*standing));
        }
        return;
    case P(net::Package::openrts_console_standing):
        next_standing_ = net::decode_console_standing(body);
        return;
    case P(net::Package::couple):
        if (const auto c = net::decode_couple(body)) coupled(*c, network, trains);
        return;
    case P(net::Package::uncouple):
        if (const auto u = net::decode_uncouple(body)) uncoupled(*u, trains);
        return;
    case P(net::Package::train_id):
        if (const auto r = net::decode_train_id_change(body)) renamed(r->first, r->second);
        return;
    case P(net::Package::substation_load):
        // The server relays the players' to its consoles (as RTS's to its dispatchers).
        if (const auto load = net::decode_substation_load(body); load && load->window > 0.0f) {
            const double t = this->now();
            std::erase_if(power_reports_, [&](const PowerReport& r) { return t - r.at > 2.5; });
            power_reports_.push_back({.key = (std::uint64_t{load->substation} << 32) | load->phase, .power = load->energy / load->window, .at = t});
        }
        return;
    case P(net::Package::substation):
        if (const auto s = net::decode_substation(body)) {
            trains.electrification().set_substation(s->id, (s->flags & 1u) != 0, s->voltage);
            const double voltage = s->voltage;
            std::cout << ((s->flags & 1u) ? trf("net: substation %u off, %g V", s->id, voltage) : trf("net: substation %u on, %g V", s->id, voltage))
                      << std::endl;
        }
        return;
    case P(net::Package::phase_voltages):
        if (const auto phases = net::decode_phase_voltages(body)) {
            for (const auto& p : *phases) trains.electrification().set_phase_voltages(p.id, p.voltages);
        }
        return;
    case P(net::Package::section_source):
        if (const auto s = net::decode_section_source(body)) {
            trains.electrification().set_section_source(s->section, s->source);
            std::cout << trf("net: section %u source %d", s->section, static_cast<int>(s->source)) << std::endl;
        }
        return;
    case P(net::Package::piece_supply):
        if (const auto p = net::decode_piece_supply(body)) trains.electrification().set_piece_supply(p->node, p->piece, p->source);
        return;
    case P(net::Package::track_object_value):
        // A dispatcher's hand on a track retarder (its point's setting).
        if (const auto v = net::decode_track_object_value(body)) {
            if (auto* retarders = network.retarders()) retarders->set(v->object, v->index, v->value);
        }
        return;
    case P(net::Package::pause):
        if (const auto paused = net::decode_pause(body)) {
            paused_ = *paused;
            std::cout << (*paused ? tr("net: paused") : tr("net: running")) << std::endl;
        }
        return;
    case P(net::Package::server_down):
        if (!down_) std::cout << tr("net: the server is gone") << std::endl;
        down_ = true;
        return;
    case P(net::Package::openrts_host_rights):
        if (const auto rights = net::decode_openrts_host_rights(body)) {
            const bool was = dispatches();
            if (rights->host) host_ = true;
            assistant_ = rights->assistant;
            if (dispatches() != was)
                std::cout << (assistant_ ? tr("net: the host made you an assistant host: Track control and commands are yours")
                                         : tr("net: you are no longer an assistant host"))
                          << std::endl;
        }
        return;
    case P(net::Package::openrts_hello):
        if (!openrts_server_) std::cout << tr("net: the server is openRTS's: players and helpers") << std::endl;
        openrts_server_ = true;
        if (const auto features = net::decode_openrts_hello(body)) {
            // A train's owners (docs/train-owners.md): no helpers asked for.
            const bool owners = (*features & net::openrts_feature_owners) != 0;
            if (owners && !owners_server_) std::cout << tr("net: the server keeps trains' owners (no helpers asked for)") << std::endl;
            owners_server_ = owners;
            free_routes_server_ = (*features & net::openrts_feature_free_routes) != 0;
            const bool chat = (*features & net::openrts_feature_chat) != 0;
            const bool voice = (*features & net::openrts_feature_voice) != 0;
            if (chat != chat_server_ || voice != voice_server_)
                std::cout << (voice ? tr("net: the server has the chat and the voice") : chat ? tr("net: the server has the chat (the voice off)")
                                                                                            : tr("net: the server has no chat (an older one)"))
                          << std::endl;
            chat_server_ = chat;
            voice_server_ = voice;
            const bool recorded = voice && (*features & net::openrts_feature_voice_recorded) != 0;
            if (recorded && !voice_recorded_) std::cout << tr("net: the server records the voice") << std::endl;
            voice_recorded_ = recorded;
            if (owners) send_rights();
            const bool fast = (*features & net::openrts_feature_fast_positions) != 0;
            if (fast != fast_positions_)
                std::cout << (fast ? tr("net: fast positions: our trains' motion 10 times a second") : tr("net: fast positions off: as RTS, every 1.5 s"))
                          << std::endl;
            // Off: the others' trains go by their RTS positions at once,
            // eased back to their delay (else they stood till those came).
            if (fast_positions_ && !fast) {
                for (auto& [_, remote] : remotes_) {
                    remote.motion.untimed();
                    remote.fast_heard = -1e9;
                }
            }
            fast_positions_ = fast;
            const bool views = (*features & net::openrts_feature_car_view) != 0;
            if (views != car_views_)
                std::cout << (views ? tr("net: cars' lights and sounds as a whole (openrts_car_view)") : tr("net: cars' lights light by light (an older server)"))
                          << std::endl;
            car_views_ = views;
        }
        if (net::openrts_hello_storm(body) && !server_storm_) std::cout << tr("net: the server's weather is a thunderstorm") << std::endl;
        server_storm_ = net::openrts_hello_storm(body);
        server_route_hash_ = net::openrts_hello_route_hash(body);
        hello_answered_ = true;
        if (const auto discord = net::openrts_hello_discord(body)) {
            if (!discord_join_) std::cout << tr("net: the server may be joined from Discord") << std::endl;
            discord_join_ = DiscordJoin{.address = net::to_utf8(discord->address), .players = discord->players, .places = discord->places};
        } else {
            discord_join_.reset();
        }
        return;
    case P(net::Package::openrts_chat):
        if (auto message = net::decode_chat(body)) {
            const auto from = message->kind == net::ChatKind::server ? std::string(tr("the server")) : net::to_utf8(message->from);
            std::cout << trf("net: chat: %s: %s", from.c_str(), net::to_utf8(message->text).c_str()) << std::endl;
            chat_in_.push_back(std::move(*message));
            if (chat_in_.size() > 200) chat_in_.erase(chat_in_.begin());
        }
        return;
    case P(net::Package::openrts_voice):
        if (auto frame = net::decode_voice(body)) {
            voice_in_.push_back(std::move(*frame));
            // Nobody takes them (a loading): the oldest go.
            if (voice_in_.size() > 500) voice_in_.erase(voice_in_.begin(), voice_in_.begin() + 100);
        }
        return;
    case P(net::Package::player_pos):
        if (auto other = net::decode_other_player(body)) {
            auto& p = players_[other->user];
            p.user = other->user;
            p.nick = net::to_utf8(other->nick);
            p.train = other->train;
            p.at = {.tile_x = other->tile_x, .tile_z = other->tile_z, .x = other->x, .y = other->y, .z = other->z};
            p.heard = now;
            auto& trail = player_trails_[other->user];
            trail.emplace_back(now, p.at);
            while (trail.size() > 2 && now - trail.front().first > 6.0) trail.pop_front();
        }
        return;
    case P(net::Package::openrts_handover_ask):
        if (const auto ask = net::decode_handover_ask(body)) hand_over(*ask, trains);
        return;
    case P(net::Package::openrts_push): {
        // Another computer's train pushing ours (the pusher): its force at
        // the end with that car.
        net::WireReader r(body);
        const auto train = r.u32();
        const auto car = r.u32();
        const float force = r.f32();
        if (!r.ok() || !std::isfinite(force) || force <= 0.0f) return;
        const auto it = owned_.find(train);
        if (it == owned_.end() || it->second.train == 0 || it->second.record.cars.empty()) return;
        const auto& cars = it->second.record.cars;
        if (cars.front().uid != car && cars.back().uid != car) return;
        trains.push_train(it->second.train, cars.front().uid == car, (std::min)(force, 5.0e6f));
        return;
    }
    case P(net::Package::openrts_handover):
        if (const auto part = net::decode_handover(body)) handover_part(*part, trains);
        return;
    case P(net::Package::helper):
        if (const auto note = net::decode_helper_note(body)) helper_note(*note, trains);
        return;
    case P(net::Package::openrts_helper_cars):
        // The engineer's train's cars, for us his helper (F5).
        if (const auto cars = net::decode_openrts_helper_cars(body);
            cars && help_ && help_->at_controls() && cars->train == help_->train) {
            const auto it = remotes_.find(cars->train);
            if (it == remotes_.end() || it->second.train == 0) return;
            TrainView::ShownCars shown{.driven = cars->driven == 0xFFFFFFFFu ? SIZE_MAX : static_cast<std::size_t>(cars->driven),
                                       .equalising = cars->equalising};
            shown.cars.reserve(cars->cars.size());
            for (const auto& c : cars->cars)
                shown.cars.push_back({.pipe_ends = c.pipe_ends,
                                      .chocks = c.chocks,
                                      .valves = c.valves,
                                      .handbrake = c.handbrake,
                                      .pipe = c.pipe,
                                      .auxiliary = c.auxiliary,
                                      .control = c.control,
                                      .cylinder = c.cylinder,
                                      .independent = c.independent,
                                      .main_reservoir = c.main_reservoir,
                                      .force = c.force,
                                      .brake_force = c.brake_force,
                                      .joint = c.joint});
            if (!helper_cars_heard_) {
                helper_cars_heard_ = true;
                std::cout << trf("net: the engineer's cars came (%zu cars, F5)", shown.cars.size()) << std::endl;
            }
            trains.set_shown_cars(it->second.train, std::move(shown));
        }
        return;
    case P(net::Package::helper_cab): {
        // The engineer's cab, for us his helper.
        const auto cab = net::decode_helper_cab(body);
        if (!cab || !help_ || !help_->at_controls() || cab->train != help_->train || !helping_view_) return;
        if (cab->packed.size() < 4) return;
        std::uint32_t size{};
        std::memcpy(&size, cab->packed.data(), 4);
        if (size == 0 || size > (8u << 20)) return;
        std::vector<std::uint8_t> raw(size);
        uLongf length = size;
        if (uncompress(raw.data(), &length, cab->packed.data() + 4, static_cast<uLong>(cab->packed.size() - 4)) != Z_OK || length != size)
            return;
        dllhost::Reader r(raw.data(), size);
        dllhost::CarOutput out;
        dllhost::read(r, out);
        if (r.failed()) return;
        auto& seen = cab_seen_[cab->car];
        const auto tested = test_switch();
        const std::uint32_t state = tested && tested->first < out.switches.size() ? out.switches[tested->first].state : 0xFFFFFFFFu;
        if (seen.first++ == 0) {
            std::cout << trf("net: the engineer's cab of car %u came: %zu switches, %zu displays, %zu screens, %zu bytes packed", cab->car + 1,
                             out.switches.size(), out.displays.size(), out.screens.size(), cab->packed.size())
                      << std::endl;
        } else if (seen.first % 100 == 0) {
            std::cout << trf("net: the engineer's cab of car %u: %zu packages", cab->car + 1, seen.first) << std::endl;
        }
        if (seen.first > 1 && tested && state != seen.second) {
            std::cout << "net: the engineer's cab of car " << cab->car + 1 << ": switch " << tested->first << " is at " << state << " now"
                      << std::endl;
        }
        seen.second = state;
        trains.set_helper_output(cab->car, std::move(out));
        if (tested && !test_switched_ && seen.first >= 10) {
            test_switched_ = true;
            std::cout << "net: test: the helper's hand puts switch " << tested->first << " at " << tested->second << std::endl;
            trains.helper_set_switch(tested->first, tested->second);
        }
        // OPENRTS_MP_HELP_SWITCHES=<id>:<state>@<s>,... (automated runs): the
        // helper's hand on those switches, each at its time from when the
        // engineer's cab first came.
        if (const auto list = environment("OPENRTS_MP_HELP_SWITCHES")) {
            static const auto came = std::chrono::steady_clock::now();
            static std::set<std::size_t> done;
            const double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - came).count();
            std::size_t index = 0;
            for (std::string rest = *list; !rest.empty(); ++index) {
                unsigned id = 0, state = 0;
                double at = 0.0;
                if (std::sscanf(rest.c_str(), "%u:%u@%lf", &id, &state, &at) == 3 && since >= at && !done.contains(index)) {
                    done.insert(index);
                    std::cout << "net: test: " << since << " s: the helper's hand puts switch " << id << " at " << state << std::endl;
                    trains.helper_set_switch(id, state);
                }
                const auto comma = rest.find(',');
                rest = comma == std::string::npos ? std::string{} : rest.substr(comma + 1);
            }
        }
        return;
    }
    case P(net::Package::helper_input): {
        // A helper's hand on our cab.
        const auto input = net::decode_helper_input(body);
        if (!input || helpers_.empty()) return;
        const auto own = owned_.find(input->train);
        if (own == owned_.end() || own->second.train == 0 || trains.train() == nullptr ||
            trains.train()->id() != own->second.train)
            return;
        switch (input->kind) {
        case net::HelperInputKind::watch:
            if (input->car != 0xFFFFFFFFu) {
                if (!cab_watched_.contains(input->car)) std::cout << trf("net: a helper is in car %u: its cab goes to him", input->car + 1) << std::endl;
                cab_watched_[input->car] = now + 3.0;
            }
            return;
        case net::HelperInputKind::operate:
            cab_due_ = 0.0; // its result to the helper with the next frame
            std::cout << trf("net: the helper's hand: car %u, switch %u to %u: %s", input->car + 1, input->id, input->state,
                             trains.helper_hand({.kind = TrainView::HelperHand::Kind::operate, .car = input->car, .id = input->id, .state = input->state})
                                 .c_str())
                      << std::endl;
            return;
        case net::HelperInputKind::drag:
            cab_due_ = 0.0;
            (void)trains.helper_hand({.kind = TrainView::HelperHand::Kind::drag, .car = input->car, .id = input->id, .delta = input->delta,
                                .release = input->release});
            return;
        }
        return;
    }
    case P(net::Package::openrts_driver_seat): {
        const auto seat = net::decode_driver_seat(body);
        if (seat) driver_seat_note(*seat, trains);
        return;
    }
    case P(net::Package::openrts_driver_control): {
        // A guest's controls for his group: we own the train he drives.
        const auto control = net::decode_driver_control(body);
        if (!control || !owned_.contains(control->train) || !trains.guest_handles()) return;
        trains.apply_guest_control(control->throttle, control->reverser, control->brake, control->independent,
                                   control->sanding, control->ep_brake, control->ep_target);
        return;
    }
    default:
        ++not_handled_[package.id];
        return;
    }
}

std::string NetSession::train_label(const std::uint32_t server_train) const {
    if (const auto it = remotes_.find(server_train); it != remotes_.end()) return net::train_name(it->second.record);
    if (const auto it = owned_.find(server_train); it != owned_.end()) return net::train_name(it->second.record);
    return std::to_string(server_train);
}

bool NetSession::server_takes_calls() const {
    if (!connection_ || connection_->protocol() != 2) return false;
    // The radio call came with protocol v2 itself (v0.72.0): an openRTS
    // server of that version or newer takes it; one naming no version is
    // taken to.
    int major = 0, minor = 0;
    if (std::sscanf(connection_->server_program().c_str(), "openRTS %d.%d", &major, &minor) != 2) return true;
    return major > 0 || minor >= 72;
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> NetSession::server_car_of(const std::uint32_t key) const {
    if (key == 0) return std::nullopt;
    const auto in = [&](const std::uint32_t id, const net::SnapshotTrain& record) -> std::optional<std::pair<std::uint32_t, std::uint32_t>> {
        for (std::size_t i = 0; i < record.cars.size(); ++i)
            if (record.cars[i].key == key) return std::pair{id, static_cast<std::uint32_t>(i)};
        return std::nullopt;
    };
    for (const auto& [id, own] : owned_)
        if (own.train != 0)
            if (const auto found = in(id, own.record)) return found;
    for (const auto& [id, remote] : remotes_)
        if (remote.train != 0)
            if (const auto found = in(id, remote.record)) return found;
    return std::nullopt;
}

std::uint32_t NetSession::car_key_of(const std::uint32_t train, const std::uint32_t car) const {
    const net::SnapshotTrain* record = nullptr;
    if (const auto own = owned_.find(train); own != owned_.end() && own->second.train != 0) record = &own->second.record;
    else if (const auto remote = remotes_.find(train); remote != remotes_.end() && remote->second.train != 0) record = &remote->second.record;
    return record && car < record->cars.size() ? record->cars[car].key : 0;
}

// Ours to the others (revision 8): at once when it comes, goes, sits down or
// gets up, up to four times a second while it moves or turns, every 5 s at rest.
void NetSession::send_body(const TrainView& trains, const double now) {
    if (connection_->revision() < net::v2::player_body_revision) return;
    using Stance = net::v2::PlayerBody::Stance;
    net::v2::PlayerBody body;
    if (const auto place = trains.engineer_body()) {
        const auto car = place->key != 0 ? server_car_of(place->key) : std::nullopt;
        if (place->key == 0) {
            body.stance = Stance::standing;
            body.tile_x = place->ground.tile_x;
            body.tile_z = place->ground.tile_z;
            body.x = static_cast<float>(place->ground.x);
            body.y = static_cast<float>(place->ground.y);
            body.z = static_cast<float>(place->ground.z);
        } else if (car) {
            body.stance = place->seated ? Stance::seated : Stance::standing;
            body.train = car->first;
            body.car = car->second;
            body.x = place->at.x;
            body.y = place->at.y;
            body.z = place->at.z;
        }
        body.heading = place->heading;
    }
    const auto had = body_sent_ ? body_sent_->stance : Stance::none;
    if (body.stance == Stance::none && had == Stance::none) return;
    bool due = body.stance != had;
    if (!due && now >= body_at_ + net::FigureTrail::every) {
        const auto way = net::way_between(*body_sent_, body);
        due = !way || *way > 0.04 || std::abs(std::remainder(body.heading - body_sent_->heading, 2.0f * 3.14159265f)) > 0.12f || now >= body_at_ + 5.0;
    }
    if (!due) return;
    connection_->send_message(net::v2::MessageType::player_body, net::v2::encode(body));
    body_sent_ = body;
    body_at_ = now;
}

std::vector<NetSession::PlayerFigure> NetSession::figures() const {
    std::vector<PlayerFigure> out;
    const double t = now();
    for (const auto& [user, trail] : figures_) {
        const auto player = players_.find(user);
        if (player == players_.end() || t - player->second.heard > 20.0) continue; // left the game
        if (auto shown = trail.at(t)) {
            const auto key = shown->body.train != 0 ? car_key_of(shown->body.train, shown->body.car) : 0u;
            if (shown->body.train != 0 && key == 0) continue;
            out.push_back({.user = user, .key = key, .shown = std::move(*shown)});
        }
    }
    return out;
}

std::vector<NetSession::Player> NetSession::players(const TrainView* trains) const {
    std::vector<Player> out;
    const double t = now();
    for (const auto& [_, p] : players_) {
        if (t - p.heard > 20.0) continue;
        out.push_back(p);
        // On foot with a figure: the name over it, as smoothly as it walks.
        if (const auto trail = figures_.find(p.user); trail != figures_.end()) {
            if (const auto shown = trail->second.at(t); shown && shown->body.train == 0) {
                const auto& b = shown->body;
                out.back().at = {.tile_x = b.tile_x, .tile_z = b.tile_z, .x = b.x, .y = b.y + figure_eye, .z = b.z};
                continue;
            }
        }
        // Riding in a train drawn here (his PlayerPlace, sent with each
        // player_pos, at least every 5 s): on his car as it is drawn this
        // frame, smoothly with it.
        if (const auto ride = rides_.find(p.user); trains && ride != rides_.end() && t - ride->second.heard < 7.0) {
            if (const auto key = car_key_of(ride->second.train, ride->second.car)) {
                if (const auto at = trains->place_in_car(key, ride->second.at)) {
                    out.back().at = *at;
                    continue;
                }
            }
        }
        // A player in another client's train: his place as far back as the
        // train is drawn (RemoteMotion::delay, a package interval and a
        // margin), so his name rides with it. Shown as heard, it ran ahead
        // of the train by its speed x 1.75 s (testers 2026-11-18: 30 m at
        // 60 km/h).
        const auto remote = p.train != 0 ? remotes_.find(p.train) : remotes_.end();
        const auto trail = player_trails_.find(p.user);
        if (remote == remotes_.end() || remote->second.train == 0 || trail == player_trails_.end() || trail->second.empty()) continue;
        const double when = t - remote->second.motion.delay();
        const auto& samples = trail->second;
        if (when <= samples.front().first) {
            out.back().at = samples.front().second;
            continue;
        }
        for (std::size_t k = 1; k < samples.size(); ++k) {
            if (samples[k].first < when) continue;
            const auto& [ta, a] = samples[k - 1];
            const auto& [tb, b] = samples[k];
            const double s = tb > ta ? (when - ta) / (tb - ta) : 1.0;
            // Across tiles: b in a's tile, then the share of the way.
            const double bx = (b.tile_x - a.tile_x) * 2048.0 + b.x, bz = (b.tile_z - a.tile_z) * 2048.0 + b.z;
            out.back().at = {.tile_x = a.tile_x, .tile_z = a.tile_z, .x = a.x + (bx - a.x) * s, .y = a.y + (b.y - a.y) * s, .z = a.z + (bz - a.z) * s};
            break;
        }
    }
    return out;
}

std::uint8_t NetSession::rights_for(const std::string& nick) const {
    const_cast<NetSession*>(this)->send_rights_load();
    const auto it = grants_.find(nick);
    return it == grants_.end() ? 0 : it->second;
}

void NetSession::set_rights(const std::string& nick, const std::uint8_t rights) {
    send_rights_load();
    if (rights) grants_[nick] = rights;
    else grants_.erase(nick);
    std::string text;
    for (const auto& [n, r] : grants_) text += n + '\t' + std::to_string(r) + ';';
    remember("mp_rights", text);
    if (connection_ && owners_server_)
        connection_->send(net::id(net::Package::helper),
                          net::encode_helper_note({.kind = net::HelperKind::rights, .value = rights, .nick = net::from_utf8(nick)}));
}

void NetSession::send_rights_load() {
    if (grants_loaded_) return;
    grants_loaded_ = true;
    const auto text = remembered("mp_rights").value_or("");
    std::size_t at = 0;
    while (at < text.size()) {
        const auto end = text.find(';', at);
        const auto item = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() : end + 1;
        const auto tab = item.find('\t');
        if (tab == std::string::npos) continue;
        const auto r = std::atoi(item.c_str() + tab + 1);
        if (r > 0 && r < 4) grants_[item.substr(0, tab)] = static_cast<std::uint8_t>(r);
    }
}

void NetSession::send_rights() {
    send_rights_load();
    if (!connection_) return;
    for (const auto& [nick, rights] : grants_)
        connection_->send(net::id(net::Package::helper),
                          net::encode_helper_note({.kind = net::HelperKind::rights, .value = rights, .nick = net::from_utf8(nick)}));
}

void NetSession::ask_to_help(const std::uint32_t server_train) {
    if (!connection_ || !openrts_server_ || server_train == 0) return;
    connection_->send(net::id(net::Package::helper), net::encode_helper_note({.kind = net::HelperKind::ask, .train = server_train}));
}

void NetSession::stop_helping() {
    if (!connection_ || !help_) return;
    connection_->send(net::id(net::Package::helper), net::encode_helper_note({.kind = net::HelperKind::ask, .train = 0}));
}

// The car of `cars` we sat in when the train we were at the controls of was
// cut (the part with it ours again: into that cab, not the one its DLL
// picks), SIZE_MAX none; used once.
std::size_t NetSession::take_cut_seat(const std::vector<net::TrainCar>& cars) {
    if (cut_seat_ == 0) return SIZE_MAX;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        if (cars[i].uid != cut_seat_) continue;
        cut_seat_ = 0;
        return i;
    }
    return SIZE_MAX;
}

// The train we are at the controls of leaves the view here (a coupling, a
// cut): out of its cab without a word to the server (we are still at its
// controls there; a "help no more" would give our share up), in again once
// it is here (help_retry_).
void NetSession::out_of_cab_for_now(TrainView& trains) {
    helping_view_ = false;
    trains.stop_helping();
    help_retry_ = help_ && help_->at_controls();
}

void NetSession::answer(const std::uint32_t user, const bool take) {
    const auto it = std::find_if(asking_.begin(), asking_.end(), [&](const Helper& h) { return h.user == user; });
    if (it == asking_.end() || !connection_) return;
    connection_->send(net::id(net::Package::helper),
                      net::encode_helper_note({.kind = net::HelperKind::answer, .train = it->train, .user = user, .value = take ? 1u : 0u}));
    asking_.erase(it);
}

void NetSession::drop_helper(const std::uint32_t user) {
    const auto it = std::find_if(helpers_.begin(), helpers_.end(), [&](const Helper& h) { return h.user == user; });
    if (it == helpers_.end() || !connection_) return;
    connection_->send(net::id(net::Package::helper),
                      net::encode_helper_note({.kind = net::HelperKind::drop, .train = it->train, .user = user}));
}

void NetSession::helper_note(const net::HelperNote& note, TrainView& trains) {
    using net::HelperKind;
    using net::HelperState;
    const auto nick = net::to_utf8(note.nick);
    switch (note.kind) {
    case HelperKind::asked:
        // A player asks to help us.
        std::erase_if(asking_, [&](const Helper& h) { return h.user == note.user; });
        asking_.push_back({.user = note.user, .train = note.train, .nick = nick});
        std::cout << trf("net: %s asks to be the helper on train %u", nick.c_str(), note.train) << std::endl;
        if (environment("OPENRTS_MP_TAKE_HELPERS")) answer(note.user, true);
        return;
    case HelperKind::helper:
        std::erase_if(asking_, [&](const Helper& h) { return h.user == note.user; });
        std::erase_if(helpers_, [&](const Helper& h) { return h.user == note.user; });
        if (note.value != 0) helpers_.push_back({.user = note.user, .train = note.train, .nick = nick, .owner = note.value == 2});
        std::cout << (note.value == 2   ? trf("net: %s at the controls of our train %u", nick.c_str(), note.train)
                      : note.value != 0 ? trf("net: %s helps on train %u", nick.c_str(), note.train)
                                        : trf("net: %s at its controls no more, train %u", nick.c_str(), note.train))
                  << std::endl;
        if (helpers_.empty()) {
            cab_sent_.clear();
            cab_watched_.clear();
        }
        return;
    case HelperKind::helping: {
        const auto state = static_cast<HelperState>(note.value);
        help_ = Help{.train = note.train, .engineer = note.user, .nick = nick, .state = state, .seat = note.seat};
        {
            const auto t = note.train;
            const auto* n = nick.c_str();
            std::string line;
            switch (state) {
            case HelperState::waiting: line = trf("net: help on train %u (%s): asked", t, n); break;
            case HelperState::helping: line = trf("net: help on train %u (%s): helping", t, n); break;
            case HelperState::owner: line = trf("net: help on train %u (%s): an owner at its controls", t, n); break;
            case HelperState::owner_away: line = trf("net: help on train %u (%s): an owner, its openRTS away: it stands", t, n); break;
            case HelperState::guest: line = trf("net: help on train %u (%s): a guest aboard", t, n); break;
            case HelperState::guest_controls: line = trf("net: help on train %u (%s): a guest at the controls", t, n); break;
            case HelperState::refused: line = trf("net: help on train %u (%s): refused", t, n); break;
            case HelperState::cannot: line = trf("net: help on train %u (%s): not possible", t, n); break;
            default: line = trf("net: help on train %u (%s): ended", t, n); break;
            }
            std::cout << line << (note.seat != 0 ? trf(", seat %u", note.seat) : std::string()) << std::endl;
            // A no on the screen, not only in the log and the Players
            // window (testers 2026-12-04: aboard by a door or as an owner,
            // "nothing happens").
            switch (state) {
            case HelperState::refused:
                trains.say(owners_server_ ? std::string(tr("Its doors are shut: in when its passenger doors stand open, or with an owner's \"doors\" right."))
                                          : trf("%s: not taken as the helper.", n));
                break;
            case HelperState::cannot: trains.say(trf("Train %u: nobody in the game drives it with openRTS, no way aboard.", t)); break;
            case HelperState::owner_away: trains.say(trf("Train %u stands: its engineer's openRTS is not in the game.", t)); break;
            default: break;
            }
        }
        if (help_->at_controls()) {
            const auto view = view_train(note.train);
            // In our cab: the server's seat (an owner's), else the one we
            // drove from when taken in (the train comes with its next
            // position, the help then).
            const int guest = state == HelperState::guest ? 1 : state == HelperState::guest_controls ? 2 : 0;
            auto seat = seat_of(note.train, note.seat);
            if (seat == SIZE_MAX && cut_seat_ != 0) seat = seat_of(note.train, cut_seat_);
            const auto problem = view ? trains.help(view, seat, state == HelperState::owner, guest, note.user == 0)
                                      : std::string(tr("the train is not here"));
            if (guest != 0) trains.set_guest_hands(guest == 2);
            helping_view_ = problem.empty();
            if (helping_view_ && guest == 0) cut_seat_ = 0;
            help_retry_ = !view && (handover_seat_ != 0 || note.seat != 0 || state == HelperState::owner);
            if (!problem.empty()) std::cout << trf("net: cannot help here: %s", problem.c_str()) << std::endl;
            if (!problem.empty() && !help_retry_) trains.say(trf("Could not get aboard train %u: %s", note.train, tr(problem.c_str())));
        } else if (helping_view_) {
            helping_view_ = false;
            trains.stop_helping();
        }
        return;
    }
    default:
        return;
    }
}

// The handover (2026-11-30): the server asks for our train's cars (they go
// into another player's train, or a part of ours goes to the player whose
// cab is in it). Their state as our simulation has it, with the cars' uids
// in the order the state numbers them; taken in while we drive it, the car
// we drive from: we go on as that player's helper in its cab.
void NetSession::hand_over(const net::HandoverAsk& ask, TrainView& trains) {
    const auto it = owned_.find(ask.train);
    if (!connection_ || it == owned_.end() || it->second.train == 0) {
        std::cout << trf("net: handover of train %u: not a train of ours here", ask.train) << std::endl;
        return;
    }
    auto& own = it->second;
    const auto* train = trains.find_train(own.train);
    if (!train || train->cars().size() != own.record.cars.size()) {
        std::cout << trf("net: handover of train %u: its cars here and on the server differ, not sent", ask.train) << std::endl;
        return;
    }
    const auto state = trains.own_state(own.train);
    if (state.empty()) return;
    // Cars of another's train ours took in here go as 0: his own state of
    // them is his, not our drawing of them.
    std::string text = "cars=";
    for (const auto& car : own.record.cars) text += std::to_string(own.taken_uids.contains(car.uid) ? 0u : car.uid) + ' ';
    text += '\n';
    text += state;
    std::uint32_t seat = 0;
    if (ask.why == 1 && driven_id(trains) == ask.train) {
        if (const auto car = trains.head_car(); car < own.record.cars.size()) seat = own.record.cars[car].uid;
    }
    net::Bytes packed(4 + compressBound(static_cast<uLong>(text.size())));
    const auto size = static_cast<std::uint32_t>(text.size());
    std::memcpy(packed.data(), &size, 4);
    uLongf length = static_cast<uLongf>(packed.size() - 4);
    if (compress2(packed.data() + 4, &length, reinterpret_cast<const Bytef*>(text.data()), size, Z_BEST_SPEED) != Z_OK) return;
    packed.resize(4 + length);
    const auto parts = net::encode_handover(ask.into, seat, packed);
    for (const auto& part : parts) connection_->send(net::id(net::Package::openrts_handover), part);
    if (seat != 0) handover_seat_ = seat;
    std::cout << (seat != 0 ? trf("net: train %u's cars handed over into train %u (%zu cars, %zu bytes in %zu parts, we go on as the helper)", ask.train,
                                  ask.into, own.record.cars.size(), packed.size(), parts.size())
                            : trf("net: train %u's cars handed over into train %u (%zu cars, %zu bytes in %zu parts)", ask.train, ask.into,
                                  own.record.cars.size(), packed.size(), parts.size()))
              << std::endl;
}

void NetSession::handover_part(const net::HandoverPart& part, TrainView& trains) {
    if (part.parts > 64) return;
    auto& parts = handover_parts_[part.into];
    if (part.part == 0) parts.assign(part.parts, {});
    if (parts.size() != part.parts) return;
    parts[part.part] = part.bytes;
    if (std::any_of(parts.begin(), parts.end(), [](const net::Bytes& p) { return p.empty(); })) return;
    net::Bytes whole;
    for (const auto& p : parts) whole.insert(whole.end(), p.begin(), p.end());
    handover_parts_.erase(part.into);
    if (whole.size() < 4) return;
    std::uint32_t size{};
    std::memcpy(&size, whole.data(), 4);
    if (size == 0 || size > (64u << 20)) return;
    std::string text(size, '\0');
    uLongf length = size;
    if (uncompress(reinterpret_cast<Bytef*>(text.data()), &length, whole.data() + 4, static_cast<uLong>(whole.size() - 4)) != Z_OK || length != size)
        return;
    handover_pending_[part.into] = std::move(text);
    std::cout << trf("net: cars handed over to us for train %u (%zu bytes)", part.into, whole.size()) << std::endl;
    put_handovers(trains);
}

// Cars handed over, into our train once it is ours here: our own state of it
// with theirs over their cars (merge_handover), their DLLs' states as
// theirs were.
void NetSession::put_handovers(TrainView& trains) {
    for (auto it = handover_pending_.begin(); it != handover_pending_.end();) {
        const auto own = owned_.find(it->first);
        if (own == owned_.end() || own->second.train == 0) {
            ++it;
            continue;
        }
        const auto& cars = own->second.record.cars;
        const auto* train = trains.find_train(own->second.train);
        if (!train || train->cars().size() != cars.size()) {
            ++it;
            continue;
        }
        std::vector<std::uint32_t> uids;
        for (const auto& car : cars) uids.push_back(car.uid);
        const auto merged = merge_handover(trains.own_state(own->second.train), it->second, uids);
        trains.restore_own_state(own->second.train, merged.text);
        trains.watch_open_ends(own->second.train);
        own->second.offered = true; // its state just handed over: no kept one offered
        std::cout << trf("net: train %u: %zu cars handed over put in (%zu lines, %zu DLLs)", it->first, merged.cars, merged.lines, merged.dlls)
                  << std::endl;
        it = handover_pending_.erase(it);
    }
}

// The car of train `server_train` we drove from when it took ours in (its
// index here), SIZE_MAX none.
std::size_t NetSession::seat_of(const std::uint32_t server_train, const std::uint32_t seat) const {
    if (seat == 0) return handover_seat(server_train);
    const auto it = remotes_.find(server_train);
    if (it == remotes_.end()) return SIZE_MAX;
    const auto& cars = it->second.record.cars;
    for (std::size_t i = 0; i < cars.size(); ++i)
        if (cars[i].uid == seat) return i;
    return SIZE_MAX;
}

std::size_t NetSession::handover_seat(const std::uint32_t server_train) const {
    if (handover_seat_ == 0) return SIZE_MAX;
    const auto it = remotes_.find(server_train);
    if (it == remotes_.end()) return SIZE_MAX;
    const auto& cars = it->second.record.cars;
    for (std::size_t i = 0; i < cars.size(); ++i)
        if (cars[i].uid == handover_seat_) return i;
    return SIZE_MAX;
}

void NetSession::driver_seat_note(const net::DriverSeat& seat, TrainView& trains) {
    if (!seat.active) {
        if (driver_seat_ && driver_seat_->train == seat.train) {
            if (owned_.contains(seat.train))
                trains.remove_guest_driver();
            else
                trains.stop_driving_as_guest();
            driver_seat_.reset();
        } else {
            trains.remove_guest_driver();
        }
        return;
    }
    if (owned_.contains(seat.train)) {
        // Host: the guest's cars are in our train after the coupling.
        driver_seat_ = DriverSeat{.train = seat.train, .cars = seat.cars};
        if (const auto problem = trains.add_guest_driver(seat.cars); !problem.empty())
            note(std::string("double traction: ") + problem);
        else
            std::cout << "net: double traction: a guest keeps " << seat.cars.size() << " car(s)" << std::endl;
        return;
    }
    // Guest: the coupled train is another client's. Its view may come with
    // the coupling package; drive it as soon as it is here.
    const auto view = view_train(seat.train);
    if (!view) {
        note("double traction: the coupled train is not here yet");
        return;
    }
    if (helping_view_) {
        trains.stop_helping();
        helping_view_ = false;
    }
    driver_seat_ = DriverSeat{.train = seat.train, .cars = seat.cars};
    if (const auto problem = trains.drive_as_guest(view, seat.cars); !problem.empty()) {
        note(std::string("double traction: ") + problem);
        driver_seat_.reset();
    } else {
        std::cout << "net: double traction: driving our locomotive group of train " << seat.train << std::endl;
    }
}

void NetSession::send_driver_control(TrainView& trains, const double t) {
    if (!driver_seat_ || owned_.contains(driver_seat_->train) || !connection_) return;
    if (t < driver_seat_->next_control) return;
    const auto& handles = trains.guest_handles();
    if (!handles) return;
    net::DriverControl control;
    control.train = driver_seat_->train;
    control.seq = ++driver_seat_->seq;
    control.throttle = static_cast<float>(handles->throttle);
    control.reverser = static_cast<std::int8_t>(handles->reverser);
    control.brake = static_cast<std::uint8_t>(handles->brake);
    control.independent = handles->independent;
    control.sanding = handles->sanding;
    control.ep_brake = handles->ep_brake;
    control.ep_target = handles->ep_target;
    connection_->send(net::id(net::Package::openrts_driver_control), net::encode_driver_control(control));
    driver_seat_->next_control = t + 0.1;
}

void NetSession::helper_streams(TrainView& trains, const double t) {
    if (!connection_ || paused_) return;
    if (!test_asked_ && openrts_server_) {
        static const auto nick = environment("OPENRTS_MP_HELP");
        if (!nick) {
            test_asked_ = true;
        } else {
            for (const auto& p : players()) {
                if (p.nick != *nick || p.train == 0) continue;
                test_asked_ = true;
                // A server with owners: aboard his train as a guest at its
                // first car (OPENRTS_MP_HELP_OPEN: as at its open doors).
                if (owners_server_) {
                    const auto it = remotes_.find(p.train);
                    if (it == remotes_.end() || it->second.record.cars.empty()) continue;
                    const bool open = environment("OPENRTS_MP_HELP_OPEN").has_value();
                    std::cout << "net: test: asking to come aboard " << p.nick << "'s train " << p.train << (open ? " at its open doors" : "")
                              << std::endl;
                    connection_->send(net::id(net::Package::helper),
                                      net::encode_helper_note({.kind = net::HelperKind::ask, .train = p.train, .value = static_cast<std::uint8_t>(open ? 1 : 0),
                                                               .seat = it->second.record.cars.front().uid}));
                    continue;
                }
                std::cout << "net: test: asking " << p.nick << " to take us as the helper on train " << p.train << std::endl;
                ask_to_help(p.train);
            }
        }
    }
    // Taken in before the train that took us was here: help once it is.
    if (help_retry_ && help_ && help_->at_controls() && !helping_view_) {
        if (const auto view = view_train(help_->train)) {
            help_retry_ = false;
            const int guest = help_->state == net::HelperState::guest ? 1 : help_->state == net::HelperState::guest_controls ? 2 : 0;
            // The cab we sat in when the train was cut, if it is in it.
            auto seat = cut_seat_ != 0 ? seat_of(help_->train, cut_seat_) : SIZE_MAX;
            if (seat == SIZE_MAX) seat = seat_of(help_->train, help_->seat);
            const auto problem = trains.help(view, seat, help_->state == net::HelperState::owner, guest, help_->engineer == 0);
            if (guest != 0) trains.set_guest_hands(guest == 2);
            helping_view_ = problem.empty();
            if (helping_view_) cut_seat_ = 0;
            std::cout << (problem.empty() ? std::string(tr("net: helping in the train that took ours in"))
                                          : trf("net: helping in the train that took ours in: %s", problem.c_str()))
                      << std::endl;
        }
    }
    // The helper: where he is, and what his hands did.
    if (helping_view_ && help_ && trains.helping() != 0) {
        // How long his hand's answer takes to come (TrainView::helper_hold).
        trains.set_helper_link(static_cast<float>((std::max)(connection_->round_trip_ms(), 0.0) * 0.001));
        // OPENRTS_MP_HELP_STEPS=<id>:<1|-1>@<s>,... (automated runs): his
        // hand steps those switches up or down as their keys do, each at its
        // time from when he came to the controls; every frame, whatever
        // comes from the engineer meanwhile (OPENRTS_MP_HELP_SWITCHES waits
        // for a cab).
        if (static const auto list = environment("OPENRTS_MP_HELP_STEPS"); list) {
            static const auto came = std::chrono::steady_clock::now();
            static std::set<std::size_t> done;
            const double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - came).count();
            std::size_t index = 0;
            for (std::string rest = *list; !rest.empty(); ++index) {
                unsigned id = 0;
                int direction = 0;
                double at = 0.0;
                if (std::sscanf(rest.c_str(), "%u:%d@%lf", &id, &direction, &at) == 3 && since >= at && !done.contains(index)) {
                    done.insert(index);
                    std::cout << "net: test: " << since << " s: the helper's hand steps switch " << id << (direction < 0 ? " down" : " up")
                              << std::endl;
                    trains.helper_step_switch(id, direction < 0 ? -1 : 1);
                }
                const auto comma = rest.find(',');
                rest = comma == std::string::npos ? std::string{} : rest.substr(comma + 1);
            }
        }
        for (const auto& hand : trains.take_helper_hands()) {
            net::HelperInput input{.train = help_->train, .car = static_cast<std::uint32_t>(hand.car), .id = hand.id, .state = hand.state,
                                   .delta = hand.delta, .release = hand.release};
            input.kind = hand.kind == TrainView::HelperHand::Kind::operate ? net::HelperInputKind::operate : net::HelperInputKind::drag;
            connection_->send(net::id(net::Package::helper_input), net::encode_helper_input(input));
        }
        if (t >= watch_due_) {
            watch_due_ = t + 1.0;
            const auto car = trains.helper_car();
            net::HelperInput input{.kind = net::HelperInputKind::watch, .train = help_->train,
                                   .car = car == SIZE_MAX ? 0xFFFFFFFFu : static_cast<std::uint32_t>(car)};
            connection_->send(net::id(net::Package::helper_input), net::encode_helper_input(input));
        }
    } else if (helping_view_ && trains.helping() == 0) {
        // He left the train here (drove one of his own): the help ends.
        helping_view_ = false;
        stop_helping();
    }
    // The engineer: the cabs his helpers are in, twenty times a second while
    // they change, every second anyway; at once after a helper's hand
    // (testers 2026-11-21: the helper's buttons answered late).
    if (helpers_.empty() || t < cab_due_) return;
    cab_due_ = t + 0.05;
    const auto driven = driven_id(trains);
    if (driven == 0) return;
    bool helped = false;
    for (const auto& h : helpers_) helped = helped || h.train == driven;
    if (!helped) return;
    // The train's cars as our simulation has them, for the helpers' F5
    // (0x45E5): their copy of it is not simulated.
    if (t >= helper_cars_due_) {
        helper_cars_due_ = t + 0.5;
        const auto own = owned_.find(driven);
        if (const auto shown = own != owned_.end() && own->second.train != 0 ? trains.shown_cars(own->second.train) : std::nullopt) {
            net::OpenrtsHelperCars out{.train = driven,
                                       .driven = shown->driven == SIZE_MAX ? 0xFFFFFFFFu : static_cast<std::uint32_t>(shown->driven),
                                       .equalising = shown->equalising};
            out.cars.reserve(shown->cars.size());
            for (const auto& c : shown->cars)
                out.cars.push_back({.pipe_ends = c.pipe_ends,
                                    .chocks = c.chocks,
                                    .valves = c.valves,
                                    .handbrake = c.handbrake,
                                    .pipe = c.pipe,
                                    .auxiliary = c.auxiliary,
                                    .control = c.control,
                                    .cylinder = c.cylinder,
                                    .independent = c.independent,
                                    .main_reservoir = c.main_reservoir,
                                    .force = c.force,
                                    .brake_force = c.brake_force,
                                    .joint = c.joint});
            connection_->send(net::id(net::Package::openrts_helper_cars), net::encode_openrts_helper_cars(out), std::uint64_t{driven} + 1, stamp(driven));
        }
    }
    std::erase_if(cab_watched_, [&](const auto& entry) {
        if (entry.second >= t) return false;
        std::cout << trf("net: no helper in car %u now", entry.first + 1) << std::endl;
        return true;
    });
    static std::vector<std::uint8_t> buffer(4u << 20);
    for (const auto& [car, _] : cab_watched_) {
        const auto out = trains.helper_output(car);
        if (!out) continue;
        if (const auto tested = test_switch(); tested && tested->first < out->switches.size()) {
            static std::uint32_t last = 0xFFFFFFFFu;
            const auto& sw = out->switches[tested->first];
            if (sw.state != last) std::cout << "net: test: our cab's switch " << tested->first << " is at " << sw.state << " (set " << sw.set_state << ")" << std::endl;
            last = sw.state;
        }
        dllhost::Writer w(buffer.data(), static_cast<std::uint32_t>(buffer.size()));
        dllhost::write(w, *out);
        if (w.overflow()) {
            trains.helper_keep_triggers(car, *out);
            continue;
        }
        net::Bytes packed(4 + compressBound(w.size()));
        const std::uint32_t size = w.size();
        std::memcpy(packed.data(), &size, 4);
        uLongf length = static_cast<uLongf>(packed.size() - 4);
        if (compress2(packed.data() + 4, &length, buffer.data(), size, Z_BEST_SPEED) != Z_OK) {
            trains.helper_keep_triggers(car, *out);
            continue;
        }
        packed.resize(4 + length);
        auto& sent = cab_sent_[car];
        bool aux_triggers = false;
        for (const auto& aux : out->aux_sound) aux_triggers = aux_triggers || !aux.triggers.empty();
        if (sent.packed == packed && t - sent.at < 1.0 && out->sound_cab.empty() && !aux_triggers) continue;
        // The server takes packages up to 0x3C00 bytes.
        if (packed.size() > 0x3B00) {
            std::cout << trf("net: the cab of car %u is too big for a package (%zu bytes)", car + 1, packed.size()) << std::endl;
            trains.helper_keep_triggers(car, *out);
            continue;
        }
        sent = {packed, t};
        // The whole cab each time: a newer one takes a queued one's place
        // (on a choked link they piled up, up to 20 a second); not one with
        // sound triggers, which would be lost (a loop its stop never reached
        // sounded on, testers 2026-12-01).
        const bool triggers = !out->sound_cab.empty() || aux_triggers;
        connection_->send(net::id(net::Package::helper_cab), net::encode_helper_cab({.train = driven, .car = car, .packed = std::move(packed)}),
                          triggers ? 0 : std::uint64_t{car} + 1);
    }
}

void NetSession::send_structure_asks(TrainView& trains) {
    const bool by_server = connection_ && connection_->revision() >= net::v2::structure_by_server_revision;
    trains.set_structure_by_server(by_server);
    for (auto& text : std::exchange(refusals_, {})) trains.say(std::move(text));
    const auto t = now();
    for (auto it = cut_asked_.begin(); it != cut_asked_.end();) it = t - it->second.at > 10.0 ? cut_asked_.erase(it) : std::next(it);
    const auto coupling_asks = trains.take_coupling_asks();
    const auto cut_asks = trains.take_cut_asks();
    if (!by_server) return;
    // The server's ids: ours (a part still waiting for its id is not known
    // there yet), the others'.
    const auto server_id = [&](const std::uint64_t train) -> std::uint32_t {
        for (const auto& [id, own] : owned_)
            if (own.train == train) return own.waiting ? 0 : id;
        for (const auto& [id, remote] : remotes_)
            if (remote.train == train) return id;
        return 0;
    };
    const auto version = [&](const std::uint32_t id) -> std::uint64_t {
        const auto it = structures_.find(id);
        return it == structures_.end() ? 0 : it->second.version;
    };
    for (const auto& c : coupling_asks) {
        const auto a = server_id(c.train);
        const auto b = server_id(c.other);
        if (a == 0 || b == 0 || !owned_.contains(a)) continue;
        const net::v2::CouplingAsk ask{.train = static_cast<net::v2::TrainId>(a),
                                       .other = static_cast<net::v2::TrainId>(b),
                                       .front = c.front,
                                       .other_front = c.other_front,
                                       .version = version(a),
                                       .other_version = version(b)};
        connection_->send_message(net::v2::MessageType::coupling_ask, net::v2::encode(ask));
        std::cout << trf("net: our train %u met train %u: the coupling asked of the server", a, b) << std::endl;
    }
    for (const auto& c : cut_asks) {
        const auto id = server_id(c.train);
        if (id == 0 || !owned_.contains(id)) continue;
        const net::v2::CutAsk ask{.train = static_cast<net::v2::TrainId>(id),
                                  .car = static_cast<std::uint32_t>(c.index),
                                  .front_part = c.front_part,
                                  .close_cocks = c.close_cocks,
                                  .keep_open = c.keep_open,
                                  .version = version(id)};
        cut_asked_[id] = {.car = ask.car, .close_cocks = c.close_cocks, .keep_open = c.keep_open, .at = t};
        connection_->send_message(net::v2::MessageType::cut_ask, net::v2::encode(ask));
        std::cout << trf("net: the cut of our train %u before car %u asked of the server", id, ask.car) << std::endl;
    }
}

void NetSession::send_couplings(TrainView& trains) {
    send_structure_asks(trains);
    const auto owned_by = [&](const std::uint64_t train) -> std::pair<std::uint32_t, Owned*> {
        for (auto& [id, own] : owned_)
            if (own.train == train) return {id, &own};
        return {0, nullptr};
    };
    for (const auto& cut : trains.take_cuts()) {
        const auto [id, own] = owned_by(cut.from);
        if (!own) continue;
        const std::uint8_t side = cut.front_part ? 1 : 0;
        auto [stay, part_cars] = net::cut_cars(own->record.cars, cut.index, side);
        own->record.cars = std::move(stay);
        own->train = cut.kept;
        own->announced = false;
        // The part is ours under a local id until the server names it
        // (0x4610); the server keeps its kind and owner (0x44FE34).
        const auto local = next_local_++;
        Owned part;
        part.record = own->record;
        part.record.id = local;
        part.record.cars = std::move(part_cars);
        part.record.pos.reset();
        part.train = cut.part;
        part.waiting = true;
        trains.share_sound(cut.part, true);
        trains.set_boardable(cut.part, true);
        trains.set_category(cut.part, category_of(part.record.subtype));
        net::Uncoupling u;
        u.train = id;
        u.car = static_cast<std::uint32_t>(cut.index);
        u.part = local;
        u.side = side;
        const auto parent = id;
        owned_[local] = std::move(part);
        if (connection_) connection_->send(net::id(net::Package::uncouple), net::encode_uncouple(u));
        std::cout << trf("net: our train %u cut before car %zu: the part waits for its id (%u)", parent, cut.index, local) << std::endl;
    }
    for (const auto& c : trains.take_couplings()) {
        const auto [a, own] = owned_by(c.survivor);
        if (!own) {
            std::cout << trf("net: a coupling here (train %llu took %llu in) is none of our trains': not sent",
                             static_cast<unsigned long long>(c.survivor), static_cast<unsigned long long>(c.absorbed))
                      << std::endl;
            continue;
        }
        // The other train: ours, another client's or the server's.
        std::uint32_t b = 0;
        net::SnapshotTrain other;
        if (const auto [id, mine] = owned_by(c.absorbed); mine) {
            b = id;
            other = mine->record;
            owned_.erase(id);
        } else {
            for (auto it = remotes_.begin(); it != remotes_.end(); ++it) {
                if (it->second.train != c.absorbed) continue;
                b = it->first;
                other = it->second.record;
                for (const auto& car : other.cars) own->taken_uids.insert(car.uid);
                taken_remotes_[b] = other;
                if (taken_remotes_.size() > 8) taken_remotes_.erase(taken_remotes_.begin());
                remotes_.erase(it);
                break;
            }
        }
        if (b == 0) {
            std::cout << trf("net: our train %u took in a train the server does not know (%llu here): not sent", a,
                             static_cast<unsigned long long>(c.absorbed))
                      << std::endl;
            continue;
        }
        // The ends: 1 the front, 0 the rear (A's cars, then B's, is A's rear
        // to B's front).
        net::Coupling out;
        out.a = a;
        out.b = b;
        out.end_a = c.absorbed_ahead ? 1 : 0;
        out.end_b = c.absorbed_ahead ? (c.absorbed_turned ? 1 : 0) : (c.absorbed_turned ? 0 : 1);
        own->record.cars = net::coupled_cars(own->record.cars, other.cars, out.end_a, out.end_b);
        own->announced = false;
        // OPENRTS_NET_HOLD_COUPLE (automated runs): our couplings not told,
        // as when the other client's reaches the server first.
        if (connection_ && !std::getenv("OPENRTS_NET_HOLD_COUPLE")) connection_->send(net::id(net::Package::couple), net::encode_couple(out));
        std::cout << trf("net: our train %u took train %u in: %zu cars", a, b, own->record.cars.size()) << std::endl;
    }
}

void NetSession::coupled(const net::Coupling& c, simulation::TrackNetwork& network, TrainView& trains) {
    if (const auto mine = owned_.find(c.a); mine != owned_.end()) {
        // Our train took B in on the server: its own coupling, a LOOSE train
        // run into ours (rts_server.exe 0x40DCDC -> 0x4501E0, sent to
        // everyone, us too). B's cars join ours here as there, or the server
        // drops every position of ours from now on (the car count).
        auto& own = mine->second;
        std::vector<net::TrainCar> b_cars;
        std::vector<net::Bytes> b_cargo;
        std::uint64_t b_train = 0;
        if (const auto b = remotes_.find(c.b); b != remotes_.end()) {
            b_cars = b->second.record.cars;
            b_cargo = b->second.record.cargo;
            b_train = b->second.train;
            remotes_.erase(b);
        } else if (const auto other = owned_.find(c.b); other != owned_.end() && other != mine) {
            b_cars = other->second.record.cars;
            b_cargo = other->second.record.cargo;
            b_train = other->second.train;
            owned_.erase(other);
        } else {
            std::cout << trf("net: the server put train %u into our train %u: no such train here", c.b, c.a) << std::endl;
            return;
        }
        const bool at_front = c.end_a == 1;
        const bool other_front = c.end_b == 1;
        auto* ours = own.train != 0 ? trains.find_train(own.train) : nullptr;
        auto* theirs = b_train != 0 ? trains.find_train(b_train) : nullptr;
        double gap = 0.0;
        if (ours && theirs) {
            const auto end_a = at_front ? ours->front_end() : ours->rear_end();
            const auto end_b = other_front ? theirs->front_end() : theirs->rear_end();
            if (end_a && end_b) {
                const simulation::TrackLocation from{end_a->node(), end_a->offset(), at_front ? end_a->forward() : !end_a->forward()};
                const simulation::TrackLocation to{end_b->node(), end_b->offset(), other_front ? !end_b->forward() : end_b->forward()};
                if (const auto d = net::track_distance(network, from, to, 50.0)) gap = (std::max)(0.0, *d);
            }
        }
        if (ours && theirs && trains.join_trains(own.train, b_train, at_front, other_front, gap)) {
            own.record.cargo = net::coupled_cargo(own.record.cargo, c.a, own.record.cars.size(), b_cargo, b_cars.size(), c.end_a, c.end_b);
            own.record.cars = net::coupled_cars(own.record.cars, b_cars, c.end_a, c.end_b);
            own.announced = false;
            std::cout << trf("net: the server put train %u into our train %u: %zu cars", c.b, c.a, own.record.cars.size()) << std::endl;
        } else {
            if (b_train != 0) trains.remove_train(b_train);
            std::cout << trf("net: the server put train %u into our train %u, which cannot take it in here: the server will drop our positions",
                             c.b, c.a)
                      << std::endl;
        }
        return;
    }
    // Another client coupled: A took B in. A's next position has every car.
    auto a = remotes_.find(c.a);
    if (a == remotes_.end()) {
        // B ours (or ours till now), and A taken into it here first: the
        // server took his coupling, A is his train again with B in it.
        const auto taken = taken_remotes_.find(c.a);
        if (taken == taken_remotes_.end()) return;
        auto& again = remotes_[c.a];
        again = {};
        again.record = taken->second;
        again.record.pos.reset();
        taken_remotes_.erase(taken);
        a = remotes_.find(c.a);
        std::cout << trf("net: train %u, taken into ours here, took ours in on the server: his again", c.a) << std::endl;
    }
    // At the controls of A or of B: out of its cab before its view goes, in
    // again once A is here (an owner of B hears of A's controls). The car
    // we sat in is kept by its uid: after the coupling the train's car list
    // has another order, and the server's next note may carry no seat (the
    // cab went to the first engine of the merged train: another cab, and
    // its sounds gone).
    if (help_ && (help_->train == c.a || help_->train == c.b) && helping_view_) {
        if (const auto car = trains.cab_car(); car != SIZE_MAX) {
            if (const auto mine = remotes_.find(help_->train); mine != remotes_.end() && car < mine->second.record.cars.size())
                cut_seat_ = mine->second.record.cars[car].uid;
        }
        out_of_cab_for_now(trains);
        std::cout << trf("net: train %u took train %u in, we are at the controls of one: out of the cab till the train is here again", c.a, c.b)
                  << std::endl;
    }
    std::vector<net::TrainCar> b_cars;
    std::vector<net::Bytes> b_cargo;
    if (const auto b = remotes_.find(c.b); b != remotes_.end()) {
        b_cars = b->second.record.cars;
        b_cargo = b->second.record.cargo;
        if (b->second.train != 0) trains.remove_train(b->second.train);
        remotes_.erase(b);
    } else if (const auto mine = owned_.find(c.b); mine != owned_.end()) {
        b_cars = mine->second.record.cars; // ours, though the server took it first (0x4601)
        b_cargo = mine->second.record.cargo;
        // Double traction: our own train waits here (standing, remembered by
        // TrainView::help) and comes back after the coupling is undone.
        if (!(driver_seat_ && driver_seat_->train == c.a)) {
            take_off(c.b, mine->second, trains);
            owned_.erase(mine);
        }
    } else {
        return;
    }
    auto& remote = a->second;
    // B's cars as ours were here may hold A's taken in: those are A's (and
    // B's cargo by its indices no longer fits).
    const auto b_count = b_cars.size();
    std::erase_if(b_cars, [&](const net::TrainCar& car) {
        return std::any_of(remote.record.cars.begin(), remote.record.cars.end(), [&](const net::TrainCar& x) { return x.uid == car.uid; });
    });
    if (b_cars.size() != b_count) b_cargo.clear();
    remote.record.cargo = net::coupled_cargo(remote.record.cargo, c.a, remote.record.cars.size(), b_cargo, b_cars.size(), c.end_a, c.end_b);
    remote.record.cars = net::coupled_cars(remote.record.cars, b_cars, c.end_a, c.end_b);
    if (remote.train != 0) trains.remove_train(remote.train);
    remote.train = 0;
    remote.motion = {};
    remote.warned = false;
    remote.pantographs.clear();
    remote.record.pos.reset();
    std::cout << trf("net: train %u took train %u in: %zu cars", c.a, c.b, remote.record.cars.size()) << std::endl;
}

void NetSession::uncoupled(const net::Uncoupling& u, TrainView& trains) {
    if (const auto mine = owned_.find(u.train); mine != owned_.end()) {
        // Someone else cut our train (another player at its joint): the
        // server made the part train u.part, ours as the train was
        // (0x44FE34 -> 0x456958). The same cut here, or our positions carry
        // cars the server no longer gives the train and are dropped.
        auto& own = mine->second;
        if (own.train == 0 || u.car == 0 || u.car >= own.record.cars.size()) return;
        // Our own cut asked of the server (revision 2): its cocks and
        // couplers as asked; another's at our joint: closed and held open.
        bool close_cocks = true, keep_open = true;
        if (const auto asked = cut_asked_.find(u.train); asked != cut_asked_.end() && asked->second.car == u.car) {
            close_cocks = asked->second.close_cocks;
            keep_open = asked->second.keep_open;
            cut_asked_.erase(asked);
        }
        const auto halves = trains.cut_train(own.train, u.car, close_cocks, keep_open);
        if (!halves) {
            std::cout << trf("net: train %u of ours cut before car %u on the server: not here", u.train, u.car) << std::endl;
            return;
        }
        auto [stay, part_cars] = net::cut_cars(own.record.cars, u.car, u.side);
        // Side 0: the part is the cars from the cut on (the rear half);
        // side 1 the cars before it.
        const auto [front_train, rear_train] = *halves;
        Owned part;
        part.record = own.record;
        part.record.id = u.part;
        part.record.cars = std::move(part_cars);
        part.record.pos.reset();
        std::tie(own.record.cargo, part.record.cargo) = net::cut_cargo(own.record.cargo, u.train, u.car, u.side, u.part);
        part.train = u.side == 0 ? rear_train : front_train;
        own.record.cars = std::move(stay);
        own.train = u.side == 0 ? front_train : rear_train;
        own.announced = false;
        trains.share_sound(part.train, true);
        trains.set_boardable(part.train, true);
        trains.set_category(part.train, category_of(part.record.subtype));
        std::cout << trf("net: our train %u cut before car %u on the server: the part is train %u (%zu cars), ours too", u.train, u.car, u.part,
                         part.record.cars.size())
                  << std::endl;
        owned_[u.part] = std::move(part);
        return;
    }
    // Another client cut its train: the part is a train of its own (kind and
    // owner as the train's, 0x44FE34); both come back with their positions.
    const auto t = remotes_.find(u.train);
    if (t == remotes_.end()) return;
    auto [stay, part_cars] = net::cut_cars(t->second.record.cars, u.car, u.side);
    auto& remote = t->second;
    // We are at its controls (one of its owners, a helper): out of its cab
    // before its view goes, telling the server nothing (we still own it
    // there), and in again once the train with our cab is here (the help
    // retried; a part with our cab given back to us: into that cab). Testers
    // 2026-12-04: the second driver lost his cab at the cut, "У вас нет
    // поезда", till the dispatcher assigned him again.
    if (help_ && help_->train == u.train && helping_view_) {
        const auto car = trains.helper_car();
        cut_seat_ = car < remote.record.cars.size() ? remote.record.cars[car].uid : help_->seat;
        out_of_cab_for_now(trains);
        std::cout << trf("net: train %u we are at the controls of was cut: out of its cab till it is here again", u.train) << std::endl;
    }
    Remote part;
    part.record = remote.record;
    part.record.id = u.part;
    part.record.cars = std::move(part_cars);
    part.record.pos.reset();
    std::tie(remote.record.cargo, part.record.cargo) = net::cut_cargo(remote.record.cargo, u.train, u.car, u.side, u.part);
    remote.record.cars = std::move(stay);
    if (remote.train != 0) trains.remove_train(remote.train);
    remote.train = 0;
    remote.motion = {};
    remote.warned = false;
    remote.record.pos.reset();
    std::cout << trf("net: train %u cut before car %u: the part is train %u (%zu cars)", u.train, u.car, u.part, part.record.cars.size())
              << std::endl;
    remotes_[u.part] = std::move(part);
}

void NetSession::renamed(const std::uint32_t from, const std::uint32_t to) {
    if (const auto mine = owned_.find(from); mine != owned_.end()) {
        auto own = std::move(mine->second);
        owned_.erase(mine);
        own.record.id = to;
        own.record.cargo = net::renamed_cargo(std::move(own.record.cargo), to);
        own.waiting = false;
        own.announced = false;
        owned_[to] = std::move(own);
        std::cout << trf("net: our train %u is train %u on the server", from, to) << std::endl;
    } else if (const auto it = remotes_.find(from); it != remotes_.end()) {
        auto remote = std::move(it->second);
        remotes_.erase(it);
        remote.record.id = to;
        remote.record.cargo = net::renamed_cargo(std::move(remote.record.cargo), to);
        remotes_[to] = std::move(remote);
    }
}

std::uint32_t NetSession::driven_id(const TrainView& trains) const {
    for (const auto& [id, own] : owned_) {
        if (own.train != 0 && trains.is_player(own.train)) return id;
    }
    return 0;
}

// Our train given back with a speed (the world on a join: the server kept
// it when our connection was lost, request 2026-12-23-8): it runs on.
void NetSession::resume_speed(const Owned& own, TrainView& trains) {
    if (own.train == 0 || !own.record.pos || std::abs(own.record.pos->speed) < 0.01f) return;
    auto* train = trains.find_train(own.train);
    if (!train) return;
    train->add_velocity(own.record.pos->speed - static_cast<float>(train->speed()));
    std::cout << trf("net: our train %u back running at %.0f km/h", own.record.id, std::abs(own.record.pos->speed) * 3.6) << std::endl;
}

bool NetSession::place_owned(const std::uint32_t id, Owned& own, simulation::TrackNetwork& network, TrainView& trains,
                             const bool drive) {
    if (!own.record.pos) return false;
    std::string why;
    const auto front = net::train_front(network, own.record, &why);
    if (!front) {
        std::cout << trf("net: our train %u: %s", id, why.c_str()) << std::endl;
        return false;
    }
    std::string error;
    own.train = trains.add_local(placed_train(own.record, *front, trains, record_keys_but(own.record)), &error);
    if (own.train == 0) {
        std::cout << trf("net: our train %u does not fit: %s", id, error.c_str()) << std::endl;
        return false;
    }
    trains.share_sound(own.train, true);
    trains.set_boardable(own.train, true);
    trains.set_category(own.train, category_of(own.record.subtype));
    own.moving = false;
    own.announced = false;
    own.lights_sent.clear();
    own.looks_sent.clear();
    own.sound_sent.clear();
    trains.set_unit_start_state(own.train, own.record.state == 0 ? 0 : own.record.state == 1 ? 1 : -1);
    if (drive) {
        const auto state = own.record.state;
        trains.set_start_state(state == 0 ? 0 : state == 1 ? 1 : -1);
        if (const auto problem = trains.board(own.train, take_cut_seat(own.record.cars)); !problem.empty()) {
            std::cout << trf("net: our train %u: %s", id, problem.c_str()) << std::endl;
        }
    }
    const auto name = net::train_name(own.record);
    std::cout << (drive ? trf("net: train %u \"%s\" is ours: driven here, %zu cars", id, name.c_str(), own.record.cars.size())
                        : trf("net: train %u \"%s\" is ours: standing here, %zu cars", id, name.c_str(), own.record.cars.size()))
              << std::endl;
    put_back_state(id, trains);
    apply_record_cargo(own.record.cargo, trains);
    return true;
}

// Our train's own state, every 30 s while it is ours here (0x45FB): the
// server keeps it, and gives it back when the train is ours again.
void NetSession::send_states(TrainView& trains, const double t) {
    if (!connection_ || console_ || !openrts_server_) return;
    // Cargo loaded here, on any train (0x461C, openRTS's body): the server
    // keeps each car's last for those who join.
    for (const auto& change : trains.take_cargo_changes(t)) {
        const auto sid = server_train(change.train);
        if (!sid) continue;
        auto cargo = net::car_cargo_of(sid, static_cast<std::uint32_t>(change.car), change.loads);
        if (change.pickup)
            cargo.pickup = {.tile_x = std::get<0>(*change.pickup), .tile_z = std::get<1>(*change.pickup), .uid = std::get<2>(*change.pickup)};
        connection_->send(net::id(net::Package::car_cargo), net::encode_openrts_car_cargo(cargo), 0, stamp(sid));
    }
    // Car menu items done here, on any train (0x45FE).
    for (const auto& a : trains.take_car_actions()) {
        if (const auto sid = server_train(a.train))
            connection_->send(net::id(net::Package::openrts_car_action),
                              net::encode_openrts_car_action({.train = sid, .car = static_cast<std::uint32_t>(a.car), .coupling = a.coupling,
                                                              .front = a.front, .item = static_cast<std::uint32_t>(a.item)}),
                              0, stamp(sid));
    }
    // The doors of the cab we are in, when they change (0x45FD): the
    // engineer's and his helpers' alike.
    {
        const std::uint32_t on = help_ ? help_->train : driven_id(trains);
        if (on != cab_doors_train_) {
            cab_doors_train_ = on;
            cab_doors_seen_.clear();
            cab_windows_seen_.clear();
            cab_doors_view_.clear();
        }
        if (on != 0) {
            for (auto& d : trains.cab_doors()) {
                auto& seen = cab_doors_seen_[d.car];
                auto& seen_windows = cab_windows_seen_[d.car];
                // A view made anew (he came in, the view changed): its doors
                // are as last told, not a change to tell.
                if (auto& view = cab_doors_view_[d.car]; view != d.cab) {
                    view = d.cab;
                    const bool told = (!seen.empty() && seen != d.open) || (!seen_windows.empty() && seen_windows != d.windows);
                    if (told) trains.set_cab_doors(d.car, seen.empty() ? d.open : seen, seen_windows.empty() ? nullptr : &seen_windows, false);
                    if (seen.empty()) seen = d.open;
                    if (seen_windows.empty()) seen_windows = d.windows;
                    continue;
                }
                if (seen.empty() && seen_windows.empty()) {
                    seen = d.open; // as it stood when we came in: nothing to tell
                    seen_windows = d.windows;
                    continue;
                }
                if (seen == d.open && seen_windows == d.windows) continue;
                seen = d.open;
                seen_windows = d.windows;
                connection_->send(net::id(net::Package::openrts_cab_doors),
                                  net::encode_openrts_cab_doors(
                                      {.train = on, .car = static_cast<std::uint32_t>(d.car), .open = d.open, .windows = d.windows}));
            }
        }
    }
    // The passenger doors, when they change (0x45FC; RTS shares none).
    for (auto& [id, own] : owned_) {
        if (own.train == 0 || own.waiting) continue;
        auto doors = trains.door_groups(own.train);
        if (doors.empty() || doors == own.doors_sent) continue;
        own.doors_sent = doors;
        connection_->send(net::id(net::Package::openrts_doors), net::encode_openrts_doors({.train = id, .groups = std::move(doors)}),
                          std::uint64_t{id} + 1, stamp(id));
    }
    const std::uint32_t driven = driven_id(trains);
    for (auto& [id, own] : owned_) {
        if (own.train == 0 || own.waiting) continue;
        if (own.ours_since < 0.0) own.ours_since = t;
        // States of it kept here for this server, less than a day old: the
        // player chooses one or none (a window), a few seconds on (the
        // server's own is in by then).
        if (!own.offered && id == driven && t - own.ours_since >= 3.0 && !handover_pending_.contains(id)) {
            own.offered = true;
            if (!kept_states(trains).empty()) {
                states_offer_ = true;
                std::cout << trf("net: train %u: states of it kept here, offered", id) << std::endl;
            }
        }
        if (restore_asked_ && id == driven) {
            std::ifstream in(*restore_asked_, std::ios::binary);
            if (in) {
                std::ostringstream text;
                text << in.rdbuf();
                trains.restore_own_state(own.train, text.str());
                own.next_state = t + 10.0;
                own.ours_since = t; // nothing kept over it till it is in
                std::cout << trf("net: train %u: state %s put back by hand", id, core::path_text(restore_asked_->filename()).c_str()) << std::endl;
            }
            restore_asked_.reset();
        }
        const bool asked = save_now_ && id == driven;
        if (asked) save_now_ = false;
        if (t < own.next_state && !asked) continue;
        own.next_state = t + 30.0;
        const auto text = trains.own_state(own.train);
        if (text.empty()) continue;
        // Not while the kept ones are offered: the state now may be the one
        // to be replaced (a save asked for is kept all the same).
        if (id == driven && ((!states_offer_ && t - own.ours_since >= 40.0) || asked)) {
            const bool dated = asked || t >= own.next_keep;
            if (dated) own.next_keep = t + 300.0;
            keep_state(own, trains, text, t, dated);
            if (asked) std::cout << trf("net: train %u: saved by the player (the server and here)", id) << std::endl;
        }
        net::Bytes packed(4 + compressBound(static_cast<uLong>(text.size())));
        const auto size = static_cast<std::uint32_t>(text.size());
        std::memcpy(packed.data(), &size, 4);
        uLongf length = static_cast<uLongf>(packed.size() - 4);
        if (compress2(packed.data() + 4, &length, reinterpret_cast<const Bytef*>(text.data()), size, Z_BEST_SPEED) != Z_OK) continue;
        packed.resize(4 + length);
        for (const auto& part : net::encode_train_state(id, packed)) connection_->send(net::id(net::Package::openrts_train_state), part, 0, stamp(id));
    }
}

// A state the server gave back, into our train once it is on the track here.
void NetSession::apply_cargo(const net::ByteView body, TrainView& trains) {
    const auto cargo = net::decode_openrts_car_cargo(body);
    if (!cargo) return;
    if (const auto view = view_train(cargo->train)) {
        trains.apply_remote_cargo(view, cargo->car, net::car_loads(*cargo));
        return;
    }
    // Not placed here yet: kept with its record, put on it when it is.
    if (const auto it = remotes_.find(cargo->train); it != remotes_.end()) {
        auto& kept = it->second.record.cargo;
        std::erase_if(kept, [&](const net::Bytes& b) {
            const auto other = net::decode_openrts_car_cargo(b);
            return other && other->car == cargo->car;
        });
        kept.emplace_back(body.begin(), body.end());
    }
}

void NetSession::apply_record_cargo(const std::vector<net::Bytes>& bodies, TrainView& trains) {
    for (const auto& body : bodies) apply_cargo(body, trains);
}

void NetSession::put_back_state(const std::uint32_t id, TrainView& trains) {
    const auto it = pending_states_.find(id);
    if (it == pending_states_.end()) return;
    const auto own = owned_.find(id);
    if (own == owned_.end() || own->second.train == 0) return;
    trains.restore_own_state(own->second.train, it->second);
    pending_states_.erase(it);
    // Not sent back at once: the state put back is kept by the server already.
    own->second.next_state = 0.0;
}

std::filesystem::path NetSession::kept_states_folder(const Owned& own, const TrainView& trains) const {
    // FNV-1a over the cars' files: the same name with other cars is another train.
    std::uint64_t hash = 1469598103934665603ull;
    for (const auto& car : own.record.cars) {
        for (const char16_t c : car.file) {
            hash ^= static_cast<std::uint64_t>(c);
            hash *= 1099511628211ull;
        }
        hash ^= 0x2Cu;
        hash *= 1099511628211ull;
    }
    std::string name = net::train_name(own.record);
    for (auto& c : name)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || (c >= 0 && c < 32)) c = '_';
    if (name.size() > 60) name.resize(60);
    char tail[24];
    std::snprintf(tail, sizeof tail, "_%08llx", static_cast<unsigned long long>(hash & 0xFFFFFFFFull));
    const std::u8string folder(reinterpret_cast<const char8_t*>(name.data()), name.size());
    std::string server = server_key_.empty() ? std::string("server") : server_key_;
    for (auto& c : server)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-')) c = '_';
    return trains.train_states_folder() / server
           / (std::filesystem::path(folder).u8string() + std::u8string(reinterpret_cast<const char8_t*>(tail)));
}

void NetSession::keep_state(const Owned& own, const TrainView& trains, const std::string& text, const double t, const bool dated) {
    static_cast<void>(t);
    std::error_code error;
    const auto folder = kept_states_folder(own, trains);
    std::filesystem::create_directories(folder, error);
    if (error) return;
    const auto write = [&](const std::filesystem::path& file) {
        const auto temporary = std::filesystem::path(file).concat(".tmp");
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (!out) return;
            out << text;
        }
        std::error_code e;
        std::filesystem::rename(temporary, file, e);
    };
    write(folder / "last.state");
    kept_cache_valid_ = false;
    if (!dated) return;
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char name[48];
    std::strftime(name, sizeof name, "%Y-%m-%d_%H-%M-%S.state", &local);
    write(folder / name);
    // The newest 12 dated ones kept.
    std::vector<std::filesystem::path> dated_files;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error))
        if (entry.path().extension() == ".state" && entry.path().filename() != "last.state") dated_files.push_back(entry.path());
    std::sort(dated_files.begin(), dated_files.end());
    for (std::size_t i = 0; i + 12 < dated_files.size(); ++i) std::filesystem::remove(dated_files[i], error);
}

std::vector<NetSession::KeptState> NetSession::kept_states(const TrainView& trains) const {
    const auto it = owned_.find(driven_id(trains));
    if (it == owned_.end()) return {};
    const auto folder = kept_states_folder(it->second, trains);
    const auto now = std::chrono::steady_clock::now();
    if (!kept_cache_valid_ || folder != kept_cache_folder_ || now - kept_cache_time_ > std::chrono::seconds(2)) {
        kept_cache_ = read_kept_states(folder);
        kept_cache_folder_ = folder;
        kept_cache_time_ = now;
        kept_cache_valid_ = true;
    }
    return kept_cache_;
}

std::vector<NetSession::KeptState> NetSession::read_kept_states(const std::filesystem::path& folder) const {
    std::vector<KeptState> out;
    std::error_code error;
    // Newest first, less than a day old (an older one is of another game).
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.path().extension() != ".state") continue;
        std::error_code e;
        const auto when = std::filesystem::last_write_time(entry.path(), e);
        if (e || now - when > std::chrono::hours(24)) continue;
        files.emplace_back(when, entry.path());
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    // A dated copy written with the last one is the same state: once.
    std::optional<std::filesystem::file_time_type> last;
    for (const auto& [when, file] : files)
        if (file.filename() == "last.state") last = when;
    for (const auto& [when, file] : files) {
        if (last && file.filename() != "last.state" && (when > *last ? when - *last : *last - when) < std::chrono::seconds(3)) continue;
        const auto time = core::file_time_to_time_t(when); // not clock_cast: core/file_time.hpp
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &time);
#else
        localtime_r(&time, &local);
#endif
        char text[32];
        std::strftime(text, sizeof text, "%d.%m %H:%M:%S", &local);
        std::string label = text;
        if (file.filename() == "last.state") label = std::string(tr("the last one")) + ", " + label;
        // What it holds (2026-11-28: a train kept braked and dead was put
        // back, its kept states all the same): the pipe at the first car,
        // the highest main reservoir and cylinder, the handbrakes on.
        {
            std::ifstream in(file, std::ios::binary);
            float pipe = -1.0f, reservoir = 0.0f, cylinder = 0.0f;
            int cars = 0, handbrakes = 0;
            for (std::string line; std::getline(in, line);) {
                if (line.rfind("state=c", 0) != 0) continue;
                const auto dot = line.find('.');
                if (dot == std::string::npos) continue;
                const auto key = std::string_view(line).substr(dot + 1);
                std::istringstream values{std::string(key.substr(key.find(' ') == std::string_view::npos ? key.size() : key.find(' ')))};
                if (key.rfind("air ", 0) == 0) {
                    float v[10]{};
                    for (auto& x : v) values >> x;
                    if (pipe < 0.0f) pipe = v[0];
                    cylinder = (std::max)(cylinder, v[2]);
                    reservoir = (std::max)(reservoir, v[9]);
                    ++cars;
                } else if (key.rfind("hand ", 0) == 0) {
                    float hand = 0.0f;
                    values >> hand;
                    if (hand > 0.01f) ++handbrakes;
                }
            }
            if (cars > 0) {
                label += "  " + trf("ТМ %.1f, ГР %.1f, ТЦ up to %.1f", pipe, reservoir, cylinder);
                if (handbrakes > 0) label += ", " + trf("handbrakes on %d of %d cars", handbrakes, cars);
                if (cylinder > 1.0f && pipe < 3.5f) label += std::string("  ") + tr("(braked)");
            }
        }
        out.push_back({file, label});
    }
    return out;
}

void NetSession::take_off(const std::uint32_t id, Owned& own, TrainView& trains) {
    static_cast<void>(id);
    if (own.train == 0) return;
    // Where it stood, for the record (the server keeps its own).
    if (const auto* train = trains.find_train(own.train)) {
        if (const auto pos = net::position_of(*train)) own.record.pos = *pos;
    }
    trains.share_sound(own.train, false);
    trains.drop(own.train);
    own.train = 0;
    own.back_at.reset();
}

// 0x4601 during play: a train becomes ours, or stops being ours. RTS keeps
// it where it is (kind 1 or kind 2 + 0x10000, 0x4C3DE0).
void NetSession::assigned(const net::TrainAssignUpdate& a, simulation::TrackNetwork& network, TrainView& trains,
                          const double now) {
    static_cast<void>(now);
    if (a.assign.mine) {
        if (owned_.contains(a.train)) return;
        Owned own;
        const auto it = remotes_.find(a.train);
        std::uint64_t kept = 0; // the train on the track here, taken back as it is
        if (it != remotes_.end()) {
            own.record = it->second.record;
            if (auto* train = it->second.train != 0 ? trains.find_train(it->second.train) : nullptr) {
                if (const auto pos = net::position_of(*train)) own.record.pos = *pos;
                if (trains.take_back(it->second.train)) kept = it->second.train;
            }
            remotes_.erase(it);
        } else {
            own.record.id = a.train;
        }
        own.record.assign = a.assign;
        own.record.kind = a.assign.kind;
        auto& placed = owned_[a.train] = std::move(own);
        std::cout << trf("net: the server gives us train %u", a.train) << std::endl;
        // Given back at a cut, the cab we sat in among its cars: its state
        // comes from the player who ran it (the handover), not from the
        // states kept here; none offered (testers 2026-12-07: the ВЛ10 given
        // back showed the saved states' window).
        for (const auto& car : placed.record.cars)
            if (cut_seat_ != 0 && car.uid == cut_seat_) placed.offered = true;
        handover_seat_ = 0; // a train of ours again: no cab of another's to help from
        if (kept != 0) {
            // Ours where it stands; its DLLs, if they ran here before, go on.
            placed.train = kept;
            placed.moving = false;
            placed.announced = false;
            trains.share_sound(kept, true);
            trains.set_boardable(kept, true);
            trains.set_category(kept, category_of(placed.record.subtype));
            // Its DLLs start as the server keeps it, cold too (the host
            // takes the start state from the train on this way in).
            trains.set_unit_start_state(kept, placed.record.state == 0 ? 0 : placed.record.state == 1 ? 1 : -1);
            if (driven_id(trains) == 0) {
                trains.set_start_state(placed.record.state == 0 ? 0 : placed.record.state == 1 ? 1 : -1);
                if (const auto problem = trains.board(kept, take_cut_seat(placed.record.cars)); !problem.empty())
                    std::cout << trf("net: %s", problem.c_str()) << std::endl;
            }
            put_back_state(a.train, trains);
        } else if (placed.record.pos && !placed.record.cars.empty()) {
            place_owned(a.train, placed, network, trains, driven_id(trains) == 0);
        }
        return;
    }
    const auto mine = owned_.find(a.train);
    if (mine == owned_.end()) return;
    std::cout << trf("net: the server takes train %u away from us: its DLLs stop where they are", a.train) << std::endl;
    auto own = std::move(mine->second);
    owned_.erase(mine);
    // Another client's now (RTS kind 2): the same train here, drawn by the
    // network; its DLLs bound but not run, as rts1.exe (0x424488).
    auto& remote = remotes_[a.train];
    remote = {};
    remote.record = std::move(own.record);
    remote.record.assign = a.assign;
    if (own.train != 0) {
        if (const auto* train = trains.find_train(own.train)) {
            if (const auto pos = net::position_of(*train)) remote.record.pos = *pos;
        }
        trains.give_away(own.train);
        remote.train = own.train;
        if (connection_) connection_->send(net::id(net::Package::state_request), net::encode_state_request(2, a.train));
    }
}

void NetSession::send_own(TrainView& trains, const double now) {
    if (!connection_) return;
    // Our trains pushing others' (the pusher, 2026-12-07): 10 times a
    // second, the force over that time, for the pushed train's owner (the
    // server sends it on, or puts it on a train it runs).
    if (last_push_ < 0.0) last_push_ = now;
    if (now - last_push_ >= 0.1) {
        const double span = now - last_push_;
        last_push_ = now;
        for (const auto& p : trains.take_pushes()) {
            if (!openrts_server_) continue;
            for (const auto& [id, remote] : remotes_) {
                if (remote.train != p.train || remote.record.cars.empty()) continue;
                net::WireWriter w;
                w.u32(id);
                w.u32(p.front ? remote.record.cars.front().uid : remote.record.cars.back().uid);
                w.f32(static_cast<float>(p.impulse / span));
                connection_->send(net::id(net::Package::openrts_push), w.data());
                break;
            }
        }
    }
    // OPENRTS_NET_DRIVE=<m/s>:<from s>:<to s> (automated runs of the network
    // game): our first train sped up at 0.5 m/s² to that speed from that
    // time, slowed at 1 m/s² to a stop after the other.
    if (static const char* drive = std::getenv("OPENRTS_NET_DRIVE"); drive) {
        static double started = -1.0, last = 0.0;
        float speed = 10.0f;
        double from = 5.0, to = 60.0;
        std::sscanf(drive, "%f:%lf:%lf", &speed, &from, &to);
        for (auto& [id, own] : owned_) {
            auto* train = own.train != 0 ? trains.find_train(own.train) : nullptr;
            if (!train || !train->placed()) continue;
            if (started < 0.0) started = last = now;
            const double clock = now - started;
            const auto dt = static_cast<float>(now - last);
            last = now;
            const float v = train->cars().front().velocity;
            if (clock >= to) {
                train->add_velocity((v > 0.0f ? (std::max)(0.0f, v - dt) : (std::min)(0.0f, v + dt)) - v);
            } else if (clock >= from) {
                train->add_velocity((std::min)(speed, v + 0.5f * dt) - v);
            }
            break;
        }
    }
    // OPENRTS_NET_UNCOUPLE=<at s>:<car> (automated runs): our driven train
    // uncoupled before that car, as from the car menu, once.
    if (static const char* cut = std::getenv("OPENRTS_NET_UNCOUPLE"); cut) {
        static double started = -1.0;
        static bool done = false;
        if (started < 0.0) started = now;
        double at = 40.0;
        int car = 1;
        std::sscanf(cut, "%lf:%d", &at, &car);
        if (!done && now - started >= at && trains.train()) {
            done = true;
            const auto problem = trains.uncouple_at(trains.train()->id(), static_cast<std::size_t>(car));
            std::cout << "net: test: uncoupled our train before car " << car + 1 << (problem.empty() ? "" : ": " + problem) << std::endl;
        }
    }
    for (auto& [id, own] : owned_) {
        if (own.train == 0 || own.waiting) continue;
        // Double traction: a guest's own train waits standing; its physics
        // is the host's train's now, not ours.
        if (driver_seat_ && !owned_.contains(driver_seat_->train)) continue;
        const auto* train = trains.find_train(own.train);
        if (!train || !train->placed()) continue;
        // The position: every 1.5 s while it moves, at once when it starts,
        // and a last one with train_stands when it stops (as rts1.exe).
        const bool moving = std::abs(train->speed()) > 0.01;
        // Standing: once when it is placed here too, so the server forgets a
        // speed it kept from before.
        const bool stopped = !moving && (own.moving || !own.announced);
        bool position_sent = false;
        if ((moving && (!own.moving || now >= own.next_position)) || stopped) {
            if (auto pos = net::position_of(*train)) {
                // A train that stands sends speed 0 exactly: the server keeps
                // the last speed (train +332), and the ТЧД console holds a
                // PLAYER train with any other as "Движется", its state and
                // player locked (0x4140A0). Physics leaves a few mm/s.
                if (!moving) {
                    pos->speed = 0.0f;
                    pos->acceleration = 0.0f;
                    for (auto& car : pos->cars) car.speed = car.acceleration = 0.0f;
                }
                connection_->send(net::id(net::Package::train_pos), net::encode_train_pos(id, *pos), std::uint64_t{id} + 1, stamp(id));
                own.next_position = now + 1.5;
                position_sent = moving;
            }
        }
        // Its motion 10 times a second while it moves, and once when it
        // stops (the server's fast positions; docs/net.md).
        // Its driver's cab end: told again when it changes (a cab change at
        // a stand), the console's routes going that way.
        // None while he has no active cab (2026-12-20): the server keeps
        // the last one told, not "the front" of a cab not there.
        const auto active = trains.train() && trains.train()->id() == own.train ? trains.active_cab_rear() : std::nullopt;
        const std::uint8_t rear_cab = active ? (*active ? 1 : 0) : 0xFF;
        // The car he drives from too, and the train's cars (a coupling or a
        // cut at a stand: the server forgets the cab car; 2026-12-20, the
        // consoles' heads at the wrong end till the train moved).
        const std::size_t head_car = rear_cab != 0xFF ? trains.head_car() : SIZE_MAX;
        const std::uint16_t cab_car = head_car < 0xFFFF ? static_cast<std::uint16_t>(head_car) : std::uint16_t{0xFFFF};
        const bool cab_changed = rear_cab != 0xFF && (rear_cab != own.rear_cab_sent || cab_car != own.cab_car_sent || train->cars().size() != own.cars_sent);
        if (fast_positions_ && ((moving && now >= own.next_motion) || stopped || cab_changed)) {
            if (const auto pos = net::position_of(*train)) {
                net::OpenrtsMotion m;
                m.train = id;
                // When the train was there: its last step by the steps' own
                // clock, not this frame's (the steps are 0.05 s; a frame's
                // clock and the steps' drift apart: the samples' spacing
                // would not be the way the train went, ±3 %).
                const double at = trains.step_time();
                // Rounded, not cut: 0.34999... s is 350 ms (cut, the samples
                // were 49, 50, 51 ms apart and the speed drawn wobbled 2 %).
                m.sent_ms = static_cast<std::uint32_t>(static_cast<std::uint64_t>(std::llround((std::max)(at, 0.0) * 1000.0)) & 0xFFFFFFFFull);
                m.node = pos->node;
                m.offset = pos->offset;
                m.direction = pos->direction;
                m.speed = moving ? pos->speed : 0.0f;
                m.acceleration = moving ? pos->acceleration : 0.0f;
                m.rear_cab = rear_cab;
                m.cab_car = cab_car;
                if (cab_changed && rear_cab != own.rear_cab_sent)
                    std::cout << (rear_cab ? trf("net: train %u driven from its rear cab", id) : trf("net: train %u driven from its front cab", id))
                              << std::endl;
                own.rear_cab_sent = rear_cab;
                if (rear_cab != 0xFF) {
                    own.cab_car_sent = cab_car;
                    own.cars_sent = train->cars().size();
                }
                {
                    // By UDP while the server answers there (experimental), else TCP.
                    // A cab change by TCP: a datagram may be lost, and the
                    // server keeps the cab end (the console's routes).
                    const auto body = net::encode_openrts_motion(m);
                    // A newer motion takes a queued one's place (not a cab
                    // change's: kept as it is).
                    if (cab_changed || !connection_->send_datagram(net::id(net::Package::openrts_train_motion), body))
                        connection_->send(net::id(net::Package::openrts_train_motion), body, cab_changed ? 0 : std::uint64_t{id} + 1, stamp(id));
                }
                if (static const bool trace = std::getenv("OPENRTS_NET_TRACE") != nullptr; trace)
                    std::cout << "net trace sent: " << at << " train " << id << " node " << m.node << " offset " << m.offset << " speed "
                              << m.speed << " acceleration " << m.acceleration << std::endl;
                {
                    // 20 a second by UDP (a step's 0.05 s), 10 by TCP.
                    const double every = connection_->datagrams_live() ? 0.05 : 0.1;
                    own.next_motion = std::max(own.next_motion + every, now + every * 0.5);
                }
            }
        }
        // Derailed cars (0x4636, as rts1.exe): when a car comes off, and with
        // each position while the train still moves. Every client lets them
        // fall itself; the server marks them (car +32 0x20, train +4 0x1000).
        {
            const auto derail = trains.derail_of(own.train);
            const auto off = static_cast<std::size_t>(std::count(derail.derailed.begin(), derail.derailed.end(), std::uint8_t{1}));
            if (off == 0) {
                own.derailed_sent = 0;
            } else if (off > own.derailed_sent || position_sent) {
                net::Derail d;
                d.train = id;
                d.derailed = derail.derailed;
                for (const auto& car : derail.cars) {
                    net::DerailedCar c;
                    c.car = static_cast<std::uint32_t>(car.car);
                    c.heading = {car.heading.x, car.heading.y, car.heading.z};
                    c.position = {static_cast<float>(car.position.x), static_cast<float>(car.position.y),
                                  static_cast<float>(car.position.z)};
                    c.tip = car.tilt;
                    c.tip_rest = car.tilt_target;
                    c.tip_third = car.tilt_target * 0.7f;
                    c.weight = car.weight;
                    c.state = car.tilt != 0.0f ? 4u : 0u;
                    d.cars.push_back(c);
                }
                connection_->send(net::id(net::Package::derail), net::encode_derail(d), 0, stamp(id));
                std::cout << trf("net: our train %u: %zu cars derailed, sent", id, off) << std::endl;
                own.derailed_sent = off;
            }
        }
        if (stopped) connection_->send(net::id(net::Package::train_stands), net::encode_train_id(id));
        own.moving = moving;
        own.announced = true;
        send_look(id, own, trains, false);
        send_view(id, own, trains, now, false);
        send_sound(id, own, trains, now);
    }
}

void NetSession::send_view(const std::uint32_t id, Owned& own, TrainView& trains, const double now, bool whole) {
    if (!connection_ || own.train == 0 || !car_views_) return;
    if (now >= own.next_view_whole) whole = true;
    if (!whole && now < own.next_view) return;
    own.next_view = now + 0.25;
    if (whole) own.next_view_whole = now + 5.0;
    const auto look = trains.look_of(own.train);
    const auto sound = trains.sound_state_of(own.train);
    const auto* train = trains.find_train(own.train);
    own.views_sent.resize(look.size());
    own.ends_sent.resize(look.size(), -1);
    for (std::size_t car = 0; car < look.size(); ++car) {
        net::OpenrtsCarView view;
        view.train = id;
        view.car = static_cast<std::uint32_t>(car);
        view.whole = whole;
        view.lights.reserve(look[car].lights.size());
        for (const auto& l : look[car].lights) view.lights.push_back(l.on ? 1 : 0);
        // Its streams only with its sound playing here (sound off: none,
        // not "all silent").
        if (car < sound.size())
            for (const auto& s : sound[car].streams) view.streams.push_back(static_cast<std::uint16_t>((std::min<std::uint32_t>)(s.current, 0xFFFF)));
        // Its brake pipe's ends (0.53.1): a coupled train made anew elsewhere
        // has every inner joint joined.
        if (train && car < train->cars().size()) view.pipe_ends = train->cars()[car].pipe_ends;
        if (view.lights.empty() && view.streams.empty() && !view.pipe_ends) continue;
        auto& sent = own.views_sent[car];
        const int ends = view.pipe_ends ? *view.pipe_ends : -1;
        if (!whole && sent.first == view.lights && sent.second == view.streams && own.ends_sent[car] == ends) continue;
        sent = {view.lights, view.streams};
        own.ends_sent[car] = ends;
        // A newer view of the car takes a queued one's place.
        connection_->send(net::id(net::Package::openrts_car_view), net::encode_openrts_car_view(view),
                          ((std::uint64_t{car} << 32) | id) + 1, stamp(id));
    }
}

void NetSession::send_sound(const std::uint32_t id, Owned& own, TrainView& trains, const double now) {
    // As rts1.exe (0x424488): every discrete trigger of the exterior sound,
    // and its variables at most every 200 ms when they changed. Slot 3.
    const auto sound = trains.take_sound(own.train);
    own.sound_sent.resize(sound.size());
    const bool values_due = now >= own.next_sound;
    // Protocol v2 revision 4: the values of all the train's cars in one
    // message when any changed (a newer in a queued one's place), not a
    // package a car (the event of 2026-12-19: 200 to 240 packages a second
    // from each driver, almost all of them these).
    const bool one_message = connection_->revision() >= net::v2::train_sound_revision;
    bool changed = false;
    for (std::size_t car = 0; car < sound.size(); ++car) {
        const auto& s = sound[car];
        for (const auto code : s.triggers) {
            net::SoundTrigger t;
            t.train = id;
            t.car = static_cast<std::uint32_t>(car);
            t.code = code;
            connection_->send(net::id(net::Package::sound_trigger), net::encode_sound_trigger(t), 0, stamp(id));
            ++triggers_sent_;
        }
        if (!values_due) continue;
        std::array<float, 9> now_values{};
        std::copy(s.vars.begin(), s.vars.end(), now_values.begin());
        now_values[8] = s.travelled;
        if (now_values == own.sound_sent[car]) continue;
        own.sound_sent[car] = now_values;
        changed = true;
        if (one_message) continue;
        net::SoundValues v;
        v.train = id;
        v.car = static_cast<std::uint32_t>(car);
        v.vars = s.vars;
        v.travelled = s.travelled;
        // SMSObject +308; the DLL host does not read it yet, RTS starts it at 1.
        v.volume = 1.0f;
        // A newer one of the car takes a queued one's place.
        connection_->send(net::id(net::Package::sound_values), net::encode_sound_values(v), ((std::uint64_t{car} << 32) | id) + 1, stamp(id));
        ++values_sent_;
    }
    if (one_message && changed) {
        net::v2::TrainSound message{.train = id, .version = stamp(id).version};
        for (std::size_t car = 0; car < sound.size(); ++car) {
            const auto& sent = own.sound_sent[car];
            net::v2::CarSound c{.car = static_cast<std::uint32_t>(car), .travelled = sent[8]};
            std::copy(sent.begin(), sent.begin() + 8, c.vars.begin());
            message.cars.push_back(c);
        }
        connection_->send_message(net::v2::MessageType::train_sound, net::v2::encode(message), std::uint64_t{id} + 1);
        values_sent_ += message.cars.size();
        ++sound_messages_sent_;
    }
    if (values_due) own.next_sound = now + 0.2;
}

void NetSession::send_look(const std::uint32_t id, Owned& own, TrainView& trains, const bool all) {
    if (!connection_ || own.train == 0) return;
    const auto look = trains.look_of(own.train);
    own.lights_sent.resize(look.size());
    own.looks_sent.resize(look.size(), {0xFF, false});
    const double t = now();
    const bool look_due = all || t >= own.next_look;
    for (std::size_t car = 0; car < look.size(); ++car) {
        const auto& c = look[car];
        auto& sent = own.lights_sent[car];
        if (sent.size() != c.lights.size()) sent.assign(c.lights.size(), 0);
        for (std::size_t k = 0; k < c.lights.size(); ++k) {
            const auto& l = c.lights[k];
            const std::uint8_t lit = l.on ? 1 : 0;
            // A new viewer of the train gets the lit ones; it starts with
            // every light off (rts1.exe sends all of them, 275 a car on an ED9M).
            if (all ? !l.on : sent[k] == lit) continue;
            net::CarLightState s;
            s.train = id;
            s.car = static_cast<std::uint32_t>(car);
            s.light = static_cast<std::uint32_t>(k);
            s.lit = l.on;
            if (l.state) {
                s.radius = l.state->radius;
                s.colour = l.state->colour;
                s.position = l.state->position;
            }
            // Its newest state takes a queued one's place.
            connection_->send(net::id(net::Package::car_light), net::encode_car_light(s),
                              ((std::uint64_t{car & 0xFFFF} << 48) | (std::uint64_t{k & 0xFFFF} << 32) | id) + 1, stamp(id));
            sent[k] = lit;
        }
        if (!look_due) continue;
        auto& seen = own.looks_sent[car];
        if (!all && seen.first == c.pantographs && seen.second == c.running) continue;
        net::CarLook out;
        out.train = id;
        out.car = static_cast<std::uint32_t>(car);
        out.kind = c.kind;
        out.pantographs = c.pantographs;
        out.running = c.running;
        connection_->send(net::id(net::Package::car_state), net::encode_car_state(out), ((std::uint64_t{car} << 32) | id) + 1, stamp(id));
        if (seen.first != c.pantographs) {
            std::cout << (c.running ? trf("net: our train %u car %zu: pantographs 0x%x, running", id, car, static_cast<unsigned>(c.pantographs))
                                    : trf("net: our train %u car %zu: pantographs 0x%x", id, car, static_cast<unsigned>(c.pantographs)))
                      << std::endl;
        }
        seen = {c.pantographs, c.running};
    }
    if (look_due) own.next_look = t + 0.25;
}

void NetSession::move_trains(simulation::TrackNetwork& network, TrainView& trains, const double now) {
    for (auto& [id, remote] : remotes_) {
        if (remote.train == 0 || remote.motion.empty()) continue;
        auto* train = trains.find_train(remote.train);
        if (!train) {
            remote.train = 0;
            continue;
        }
        remote.motion.tick(now);
        const auto target = remote.motion.at(network, now);
        const auto front = train->front_end();
        if (!target || !front) continue;
        const simulation::TrackLocation here{front->node(), front->offset(), front->forward()};
        // Laid again from its head every 5 s: its cars behind follow the
        // junctions as they are here, and one set otherwise till the server
        // told it again left them on the wrong track (testers 2026-11-21).
        bool relay = false;
        if (now >= remote.next_relay) {
            remote.next_relay = now + 5.0;
            // Only when its tail, laid from its head along the junctions as
            // they are now, is not where it lies (nor while derailed: laying
            // it again puts its cars back on the rails).
            const auto rear = train->rear_end();
            const auto& cars = train->cars();
            const bool derailed = std::any_of(cars.begin(), cars.end(), [](const auto& c) { return c.derailed; });
            simulation::TrackTraveller laid(network, here.node, here.offset, here.forward);
            if (!derailed && rear && laid.move(-train->length()).ok()) {
                const bool apart = laid.node() != rear->node() || std::abs(laid.offset() - rear->offset()) > 1.0;
                if (apart) {
                    relay = true;
                    std::cout << trf("net: train %u laid again from its head: its cars were on another track than the junctions here give", id)
                              << std::endl;
                }
            }
        }
        const auto d = relay ? std::optional<double>{} : net::track_distance(network, here, *target, 300.0);
        if (d) {
            if (std::abs(*d) > 1e-4) train->shift(*d);
        } else {
            std::string error;
            if (!train->place(network, target->node, target->offset, target->forward, &error)) {
                std::cout << trf("net: train %u: %s", id, error.c_str()) << std::endl;
            }
        }
        // Drawn where it was put for this frame, not between the steps.
        trains.show_remote_now(remote.train);
        const float speed = remote.motion.speed_at(now);
        const double found = train->speed();
        if (std::abs(train->speed() - speed) > 1e-3) train->add_velocity(speed - static_cast<float>(train->speed()));
        // A TRAFFIC train the server drives: nobody sends its sound, so its
        // engines go by the seeming throttle worked out here from its
        // acceleration, as RTS's clients do for its AI trains (0x424488,
        // from 0x4604's). Until 2026-12-10 only its wheels were heard
        // (testers).
        {
            const bool traffic = remote.record.kind == 2;
            float throttle = 0.1f;
            bool pulling = false;
            if (traffic && remote.record.pos) {
                auto settings = simulation::default_traffic_settings(*train, 0.0f);
                if (remote.traffic_top > 0.0f) settings.max_speed = remote.traffic_top;
                if (remote.traffic_acceleration > 0.0f) settings.acceleration = remote.traffic_acceleration;
                // Along the way it runs (its speed's sign, towards its front).
                const float a = remote.record.pos->acceleration;
                const float along = std::abs(speed) < 0.01f ? std::abs(a) : (speed > 0.0f ? a : -a);
                throttle = simulation::traffic_throttle(along, std::abs(speed), settings);
                pulling = along > 0.0f;
            }
            trains.set_remote_traffic(remote.train, traffic, throttle, pulling);
        }
        // OPENRTS_NET_TRACE=1 (automated runs): each frame, how the train
        // moved since the last and how far behind it is drawn.
        if (static const bool trace = std::getenv("OPENRTS_NET_TRACE") != nullptr; trace) {
            std::cout << "net trace: " << now << " train " << id << " moved " << (d ? *d : 0.0) << " speed " << speed << " found " << found << " delay "
                      << remote.motion.delay() << (remote.motion.timed() ? " timed" : " rts") << std::endl;
        }
    }
}

HandoverMerge merge_handover(const std::string& ours, const std::string& theirs, const std::vector<std::uint32_t>& uids) {
    HandoverMerge out;
    // Their car i is our car to[i] (by uid).
    std::map<std::size_t, std::size_t> to;
    std::istringstream given(theirs);
    std::string line;
    while (std::getline(given, line)) {
        if (line.rfind("cars=", 0) != 0) continue;
        std::istringstream list(line.substr(5));
        std::size_t i = 0;
        for (std::uint32_t uid{}; list >> uid; ++i)
            for (std::size_t j = 0; uid != 0 && j < uids.size(); ++j)
                if (uids[j] == uid) to[i] = j;
        break;
    }
    out.cars = to.size();
    // A car's own key (c3.air, k3.dll ..., a3.state): its letter and index.
    const auto car_of = [](const std::string_view key) -> std::optional<std::pair<char, std::size_t>> {
        if (key.size() < 3 || (key[0] != 'c' && key[0] != 'k' && key[0] != 'a')) return std::nullopt;
        std::size_t at = 1;
        while (at < key.size() && key[at] >= '0' && key[at] <= '9') ++at;
        if (at == 1 || at >= key.size() || key[at] != '.') return std::nullopt;
        return std::pair{key[0], static_cast<std::size_t>(std::strtoull(std::string(key.substr(1, at - 1)).c_str(), nullptr, 10))};
    };
    const auto motion = [](const std::string_view key) { return key.size() > 2 && key[0] == 'c' && key.substr(key.find('.')) == ".motion"; };
    std::set<std::size_t> theirs_here;
    for (const auto& [_, j] : to) theirs_here.insert(j);
    // Ours, but over their cars (their motion stays ours: the train as it
    // moves here); our DLLs stay as they run.
    std::istringstream mine(ours);
    while (std::getline(mine, line)) {
        if (line.rfind("state=", 0) != 0) continue;
        const auto body = std::string_view(line).substr(6);
        const auto key = body.substr(0, body.find(' '));
        if (const auto car = car_of(key); car && theirs_here.contains(car->second) && !motion(key)) continue;
        out.text += line + '\n';
    }
    // Theirs, their cars renumbered.
    given.clear();
    given.seekg(0);
    while (std::getline(given, line)) {
        if (line.rfind("state=", 0) == 0) {
            const auto body = std::string_view(line).substr(6);
            const auto key = body.substr(0, body.find(' '));
            const auto car = car_of(key);
            if (!car || !to.contains(car->second) || motion(key)) continue;
            out.text += "state=" + std::string(1, car->first) + std::to_string(to.at(car->second)) + std::string(body.substr(body.find('.'))) + '\n';
            ++out.lines;
        } else if (line.rfind("dll=", 0) == 0) {
            const auto space = line.find(' ', 4);
            if (space == std::string::npos) continue;
            const auto car = static_cast<std::size_t>(std::strtoull(line.substr(4, space - 4).c_str(), nullptr, 10));
            if (!to.contains(car)) continue;
            out.text += "dll=" + std::to_string(to.at(car)) + line.substr(space) + '\n';
            ++out.dlls;
        }
    }
    return out;
}

} // namespace openrts::viewer
