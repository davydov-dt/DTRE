#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// A user-hosted room's outbound streams to the relay (relay/README.md): each
// stream says HOST <room> <secret>, waits for OK, then connects to the local
// server's port and copies bytes both ways. No incoming port is opened.
namespace openrts::server {

struct RelayBridgeSettings {
    std::string relay_address; // host:port of the relay's native data port
    std::string room;
    std::string secret;
    std::uint16_t local_port = 0;
    int streams = 8;
};

class RelayBridge {
public:
    RelayBridge();
    ~RelayBridge();
    RelayBridge(const RelayBridge&) = delete;
    RelayBridge& operator=(const RelayBridge&) = delete;

    // Starts the stream threads; `log` gets a line on a failed connect.
    void start(RelayBridgeSettings settings, std::function<void(const std::string&)> log);
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::server
