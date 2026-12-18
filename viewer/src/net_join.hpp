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
// its season and weather. On failure `error` says why.
[[nodiscard]] std::optional<openrts::net::LoginReply> login_server(openrts::net::RtsConnection& connection,
                                                                  const std::string& address, const std::string& nick,
                                                                  bool console, std::string* error = nullptr);

// After the login: the wait for a train the dispatcher assigns, then the
// startup snapshot. Packages after its end go to `early`. On failure `error`
// says why.
[[nodiscard]] std::optional<openrts::net::Bytes> wait_for_world(openrts::net::RtsConnection& connection,
                                                               const std::string& address, const std::string& nick,
                                                               const std::string& route,
                                                               std::vector<openrts::net::ReceivedPackage>& early,
                                                               bool console, std::string* error = nullptr,
                                                               const std::atomic<bool>* cancel = nullptr);

} // namespace openrts::viewer
