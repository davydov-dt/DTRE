#include "net_join.hpp"

#include <chrono>
#include <cstdio>
#include <iostream>
#include <thread>

#include <openrts/core/core.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

void report_status(const std::string_view what) { std::cout << "status: " << what << std::endl; }

std::optional<openrts::net::LoginReply> login_server(openrts::net::RtsConnection& connection, const std::string& address,
                                                     const std::string& nick, const bool console, std::string* error,
                                                     const std::string& password, const std::string& relay_room,
                                                     const std::string& relay_ticket) {
    namespace net = openrts::net;
    report_status("connecting " + address);
    // openRTS's protocol v2 first, RTS's when the server speaks only that
    // (docs/net.md, "Protocol v2").
    connection.set_program("openRTS " + openrts::core::version_text());
    const auto login = connection.connect(address, net::from_utf8(nick), 10000, console, net::from_utf8(password),
                                          net::Protocol::automatic, relay_room, relay_ticket);
    if (!login.ok()) {
        std::cerr << trf("Server %s: %s", address.c_str(), login.error.c_str());
        std::string why = "unreachable";
        std::string message;
        // The server took the connection and said nothing, twice: not "not
        // there", not "another version".
        if (login.no_answer) {
            why = "no-answer";
            message = tr("The server does not answer, try again.");
        }
        switch (login.refused) {
        case 0:
            if (why == "unreachable")
                message = trf("The server %s does not answer: check the address and the port.", address.c_str());
            break;
        case 0x4701:
            std::cerr << tr(" (the nickname is in use)");
            why = "refused nick";
            message = trf("The nick %s is in use on the server: choose another.", nick.c_str());
            break;
        case 0x4702:
            std::cerr << (console ? tr(" (a dispatcher from another computer: the server has no dispatcher password, or not this nick)")
                                  : tr(" (the server takes no new players)"));
            why = console ? "refused console" : "refused full";
            message = console ? tr("The server lets in the dispatcher from another computer only with its dispatcher password, and it has none set.")
                              : tr("The server takes no new players.");
            break;
        case 0x4707:
            std::cerr << tr(" (a wrong dispatcher password)");
            why = "refused password";
            message = tr("The dispatcher password is wrong.");
            break;
        case 0x4705:
            // A v2 server names the revisions it speaks; RTS's, its protocol
            // 101; a v2 server refuses RTS's login as such.
            if (login.refusal && !login.refusal->needs.empty()) {
                std::cerr << trf(" (the server takes openRTS %s or newer, this one is %s)", login.refusal->needs.c_str(),
                                 std::string(openrts::core::version()).c_str());
                why = "refused old " + login.refusal->needs;
                message = trf("The server takes openRTS %s or newer, this one is %s: update the game.", login.refusal->needs.c_str(),
                              std::string(openrts::core::version()).c_str());
            } else if (login.refusal) {
                std::cerr << trf(" (the server speaks protocol 2 revisions %u to %u)", login.refusal->oldest, login.refusal->newest);
                why = "refused revision";
                message = tr("The server speaks another revision of openRTS's protocol: the game or the server needs an update.");
            } else if (login.rts_on_v2) {
                std::cerr << tr(" (the server speaks openRTS's protocol 2 alone)");
                why = "refused rts-on-v2";
                message = tr("The server takes openRTS's protocol 2 alone, not RTS's login.");
            } else {
                std::cerr << tr(" (not protocol 101)");
                why = "refused version";
                message = tr("The server speaks another protocol version (RTS's is 101).");
            }
            break;
        default: {
            std::cerr << trf(" (code 0x%x)", static_cast<unsigned>(login.refused));
            char code[16];
            std::snprintf(code, sizeof code, "0x%04X", static_cast<unsigned>(login.refused));
            why = std::string("refused ") + code;
            message = trf("The server refused the login (code %s).", code);
            break;
        }
        }
        // The line ends before the status line (one file for both).
        std::cerr << std::endl;
        report_status(why);
        if (error) *error = std::move(message);
        return std::nullopt;
    }
    const auto& reply = *login.reply;
    std::cout << trf("net: logged in to %s as %s; route %s; season %d, weather %d; %s", address.c_str(), nick.c_str(),
                     net::to_utf8(reply.route).c_str(), int(reply.season), int(reply.weather), net::to_utf8(reply.description).c_str())
              << std::endl;
    std::cout << (login.protocol == 2 ? trf("net: protocol 2, revision %u", static_cast<unsigned>(reply.version))
                                      : std::string(tr("net: RTS's protocol (the server speaks no protocol 2)")))
              << std::endl;
    return reply;
}

std::optional<openrts::net::Bytes> wait_for_world(openrts::net::RtsConnection& connection, const std::string& address,
                                                  const std::string& nick, const std::string& route,
                                                  std::vector<openrts::net::ReceivedPackage>& early, const bool console,
                                                  std::string* error, const std::atomic<bool>* cancel, const bool host,
                                                  const bool enter_without_train) {
    namespace net = openrts::net;
    bool asked = false;
    // As RTS: an openRTS player waits for the dispatcher's train unless the
    // command line asked otherwise (--mp-no-train); the room's host does not
    // wait: its game is the dispatcher too. A guest of a user-hosted room
    // enters the world at once and waits for the assignment there.
    const bool without_train = host || enter_without_train;
    if (console) {
        // The dispatcher's console needs no train: the world at once.
        std::cout << tr("net: the dispatcher's console; asking for the world") << std::endl;
        report_status("loading");
        connection.send(net::id(net::Package::snapshot), {});
        asked = true;
    } else {
        std::cout << trf("net: waiting for a train: assign one to %s on the dispatcher console", nick.c_str()) << std::endl;
        report_status("waiting " + route);
        // An openRTS server answers it and lets an openRTS player in without
        // a train (docs/net.md, "Players and helpers"); rts_server.exe leaves it.
        connection.send(net::id(net::Package::openrts_hello), net::encode_openrts_hello(net::openrts_player_features));
    }

    bool collecting = false;
    bool done = false;
    net::WireWriter world;
    const auto started = std::chrono::steady_clock::now();
    while (!done) {
        if (cancel && cancel->load()) {
            report_status("cancelled");
            if (error) *error = tr("The connection was cancelled.");
            return std::nullopt;
        }
        for (auto& package : connection.receive()) {
            if (done) {
                early.push_back(std::move(package));
                continue;
            }
            if (package.id == net::id(net::Package::server_down)) {
                std::cerr << trf("Server %s closed the connection", address.c_str()) << std::endl;
                // Why, when it said (a player waiting for a train saw only
                // "closed" when his nick logged in again elsewhere).
                const auto bye = connection.bye();
                const char* reason = "";
                if (bye) {
                    switch (bye->reason) {
                    case net::v2::ByeReason::taken_over: reason = " taken-over"; break;
                    case net::v2::ByeReason::kicked: reason = " kicked"; break;
                    case net::v2::ByeReason::server_stops: reason = " stops"; break;
                    case net::v2::ByeReason::timed_out: reason = " timed-out"; break;
                    case net::v2::ByeReason::flooding: reason = " flooding"; break;
                    default: break;
                    }
                    if (!bye->text.empty()) std::cerr << trf("the server's reason: %s", bye->text.c_str()) << std::endl;
                }
                report_status(std::string("closed") + reason);
                if (error) {
                    const std::string_view detail = reason[0] == ' ' ? std::string_view(reason + 1) : std::string_view();
                    if (bye && !bye->text.empty()) *error = bye->text;
                    else if (detail == "taken-over")
                        *error = tr("Someone logged in under your nick again (another game window or another computer): the server keeps the latest login.");
                    else if (detail == "kicked") *error = tr("The dispatcher disconnected you from the server.");
                    else if (detail == "stops") *error = tr("The server was stopped.");
                    else if (detail == "timed-out")
                        *error = tr("The server heard nothing from the game for too long and closed the connection.");
                    else if (detail == "flooding") *error = tr("The server disconnected the game: it sent too much at once.");
                    else *error = tr("The server closed the connection.");
                }
                return std::nullopt;
            }
            // The chat's lines while waiting (its history, the dispatcher's
            // word) go on to the game's chat; the voice waits for the world.
            if (package.id == net::id(net::Package::openrts_chat)) {
                if (early.size() < 200) early.push_back(std::move(package));
                continue;
            }
            if (package.id == net::id(net::Package::openrts_voice)) continue;
            // An openRTS server lets an openRTS player in without a train;
            // only when asked (--mp-no-train): as RTS, the player waits for
            // the dispatcher's train (testers 2026-11-21).
            if (!asked && without_train && package.id == net::id(net::Package::openrts_hello)) {
                std::cout << tr("net: an openRTS server: into the world without a train (the dispatcher may give one, a player may take you as his helper)")
                          << std::endl;
                report_status("loading");
                connection.send(net::id(net::Package::snapshot), {});
                asked = true;
                continue;
            }
            if (!asked) {
                const auto assign = package.id == net::id(net::Package::train_assign)
                                        ? net::decode_train_assign(package.body)
                                        : std::nullopt;
                if (assign && assign->assign.mine) {
                    std::cout << trf("net: train %u assigned; asking for the world", assign->train) << std::endl;
                    report_status("loading");
                    connection.send(net::id(net::Package::snapshot), {});
                    asked = true;
                }
                // A train the server runs given to us (docs/car-architecture.md
                // step 5 part 6): at its controls as the server's helper; the
                // note goes on to the session with the world.
                // An owner of a train (docs/train-owners.md): its world too,
                // at its controls or waiting for its openRTS.
                if (package.id == net::id(net::Package::helper)) {
                    if (const auto note = net::decode_helper_note(package.body);
                        note && note->kind == net::HelperKind::helping &&
                        (note->value == static_cast<std::uint8_t>(net::HelperState::helping) ||
                         note->value == static_cast<std::uint8_t>(net::HelperState::owner) ||
                         note->value == static_cast<std::uint8_t>(net::HelperState::owner_away))) {
                        std::cout << (note->value == static_cast<std::uint8_t>(net::HelperState::helping)
                                          ? trf("net: train %u given to us, run by the server; asking for the world", note->train)
                                          : trf("net: train %u is ours with others; asking for the world", note->train))
                                  << std::endl;
                        report_status("loading");
                        connection.send(net::id(net::Package::snapshot), {});
                        asked = true;
                        early.push_back(std::move(package));
                    }
                }
                continue;
            }
            if (package.id == net::id(net::Package::snapshot_again)) {
                std::cerr << trf("Server %s will not send the world (0x4703)", address.c_str()) << std::endl;
                report_status("no-world");
                if (error) *error = tr("The server did not send the world.");
                return std::nullopt;
            }
            if (package.id == net::id(net::Package::login) && package.body.empty()) collecting = true;
            if (!collecting) continue;
            world.frame(package.id, package.body);
            if (package.id == net::id(net::Package::snapshot)) done = true;
        }
        if (done) break;
        if (std::chrono::steady_clock::now() - started > std::chrono::minutes(30)) {
            std::cerr << trf("Server %s: no train assigned in 30 minutes", address.c_str()) << std::endl;
            report_status("timeout");
            if (error) *error = tr("No train was assigned in 30 minutes.");
            return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return world.take();
}

} // namespace openrts::viewer
