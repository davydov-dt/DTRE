#pragma once

// The relay's room API (relay/README.md): public rooms of user-hosted games,
// creating and closing one's room, joining it by its code (user-hosted rooms,
// docs/ru/net.md). Blocking: call on a worker, not on the frame's thread.

#include <string>
#include <vector>

namespace openrts::game::mp {

struct RoomSummary {
    std::string id;
    std::string title;
    std::string route;
    std::string host;
    std::string protocol;
    std::string gameVersion;
    std::string routeHash;
    int players = 0;
    int maxPlayers = 0;
};

struct RoomList {
    bool ok = false;
    int status = 0;
    std::string error;
    std::vector<RoomSummary> rooms;
};

struct RoomCreated {
    bool ok = false;
    int status = 0;
    std::string error;
    std::string roomId;
    std::string hostSecret;
    std::string dataHost;
    int dataPort = 0;
    int nativeDataPort = 0;
    long long expiresAt = 0;
};

struct RoomJoin {
    bool ok = false;
    int status = 0;
    std::string error;
    std::string roomId;
    std::string ticket;
    std::string dataHost;
    int dataPort = 0;
    int nativeDataPort = 0;
    long long expiresAt = 0;
};

struct RoomHeartbeat {
    bool ok = false;
    int status = 0;
    std::string error;
    long long expiresAt = 0;
    int players = 0;
    int maxPlayers = 0;
};

// The relay's API address: OPENRTS_RELAY_API when set, else the VPS.
[[nodiscard]] std::string relay_api_base();
// The address the native game's relay streams connect to: the plain data
// port (nativeDataPort, else dataPort) of `host`.
[[nodiscard]] std::string relay_data_address(const std::string& host, int native_port, int tls_port);

[[nodiscard]] RoomList list_rooms(const std::string& token);
[[nodiscard]] RoomCreated create_room(const std::string& token, const std::string& visibility, const std::string& title,
                                      const std::string& route, int max_players = 16);
[[nodiscard]] RoomJoin join_room(const std::string& token, const std::string& room_id);
[[nodiscard]] RoomHeartbeat heartbeat_room(const std::string& token, const std::string& room_id);
[[nodiscard]] bool close_room(const std::string& token, const std::string& room_id, std::string* error = nullptr);

} // namespace openrts::game::mp
