#pragma once

// Joining an RTS server as a player: the login and the wait for the world.
// Shared by the viewer's --mp-connect and the start menu's own network game.

#include <atomic>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/net/connection.hpp>

namespace openrts::viewer {

// One line "status: <word> [detail]" for the log.
void report_status(std::string_view what);

// Logs in as a player (docs/net.md, "Observer"). The reply names the route,
// its season and weather. On failure `error` says why. `password` is the
// host's token for a user-hosted room; `relay_room`/`relay_ticket` join the
// room through the relay before the login.
[[nodiscard]] std::optional<openrts::net::LoginReply> login_server(openrts::net::RtsConnection& connection,
                                                                  const std::string& address, const std::string& nick,
                                                                  bool console, std::string* error = nullptr,
                                                                  const std::string& password = {},
                                                                  const std::string& relay_room = {},
                                                                  const std::string& relay_ticket = {});

// After the login: the wait for a train the dispatcher assigns, then the
// startup snapshot. Packages after its end go to `early`. On failure `error`
// says why. `host`: the room's host walks into the world without a train and
// gets trains later as its dispatcher. `enter_without_train`: a guest of a
// user-hosted room enters the world at once and flies freely while waiting
// for the host to assign him a train.
[[nodiscard]] std::optional<openrts::net::Bytes> wait_for_world(openrts::net::RtsConnection& connection,
                                                               const std::string& address, const std::string& nick,
                                                               const std::string& route,
                                                               std::vector<openrts::net::ReceivedPackage>& early,
                                                               bool console, std::string* error = nullptr,
                                                               const std::atomic<bool>* cancel = nullptr, bool host = false,
                                                               bool enter_without_train = false);

} // namespace openrts::viewer
