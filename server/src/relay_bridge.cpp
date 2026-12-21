#include "relay_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace openrts::server {

namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket no_socket = INVALID_SOCKET;
void close_socket(const Socket s) { closesocket(s); }
void shut_socket(const Socket s) { shutdown(s, SD_BOTH); }
int last_socket_error() { return WSAGetLastError(); }
bool would_block(const int error) { return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS; }
struct WinsockInit {
    bool ok = false;
    WinsockInit() {
        WSADATA data{};
        ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ~WinsockInit() {
        if (ok) WSACleanup();
    }
};
bool network_ready() {
    static WinsockInit init;
    return init.ok;
}
#else
using Socket = int;
constexpr Socket no_socket = -1;
void close_socket(const Socket s) { ::close(s); }
void shut_socket(const Socket s) { ::shutdown(s, SHUT_RDWR); }
int last_socket_error() { return errno; }
bool would_block(const int error) { return error == EWOULDBLOCK || error == EINPROGRESS || error == EAGAIN; }
bool network_ready() { return true; }
#endif

bool wait_ready(const Socket s, const bool write, const int timeout_ms) {
#ifdef _WIN32
    WSAPOLLFD fd{};
    fd.fd = s;
    fd.events = write ? POLLWRNORM : POLLRDNORM;
    return WSAPoll(&fd, 1, timeout_ms) > 0 && (fd.revents & (POLLRDNORM | POLLWRNORM | POLLERR | POLLHUP)) != 0;
#else
    pollfd fd{};
    fd.fd = s;
    fd.events = write ? POLLOUT : POLLIN;
    return poll(&fd, 1, timeout_ms) > 0;
#endif
}

void set_nonblocking(const Socket s) {
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0) fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
}

// Connects with a deadline; no_socket on failure or when `stop` is set.
Socket connect_to(const std::string& host, const std::string& port, const int timeout_ms, const std::atomic<bool>& stop) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) != 0 || !found) return no_socket;
    Socket out = no_socket;
    for (auto* a = found; a && !stop; a = a->ai_next) {
        const Socket s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == no_socket) continue;
        set_nonblocking(s);
        const int rc = ::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen));
        bool ok = rc == 0;
        if (!ok && would_block(last_socket_error())) {
            if (wait_ready(s, true, timeout_ms)) {
                int error = 0;
#ifdef _WIN32
                int length = sizeof error;
#else
                socklen_t length = sizeof error;
#endif
                ok = getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) == 0 && error == 0;
            }
        }
        if (!ok) {
            close_socket(s);
            continue;
        }
        int on = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
        // Back to blocking: a stream waits for the relay's OK as long as it takes.
#ifdef _WIN32
        u_long off = 0;
        ioctlsocket(s, FIONBIO, &off);
#else
        const int flags = fcntl(s, F_GETFL, 0);
        if (flags >= 0) fcntl(s, F_SETFL, flags & ~O_NONBLOCK);
#endif
        out = s;
        break;
    }
    freeaddrinfo(found);
    return out;
}

bool send_bytes(const Socket s, const char* data, std::size_t left) {
    while (left > 0) {
        const auto sent = ::send(s, data, static_cast<int>(std::min<std::size_t>(left, 1 << 16)), 0);
        if (sent <= 0) return false;
        data += sent;
        left -= static_cast<std::size_t>(sent);
    }
    return true;
}

bool send_all(const Socket s, const std::string_view text) { return send_bytes(s, text.data(), text.size()); }

// The relay's answer line: "OK" or "ERR ...".
std::string read_line(const Socket s) {
    std::string line;
    for (std::size_t i = 0; i < 128; ++i) {
        char c = 0;
        const auto got = ::recv(s, &c, 1, 0);
        if (got <= 0) return {};
        if (c == '\n') break;
        if (c != '\r') line.push_back(c);
    }
    return line;
}

// Copies both ways until either side closes, then shuts both.
void copy_both(const Socket a, const Socket b, const std::atomic<bool>& stop, const std::vector<Socket*>& active, std::mutex& mutex) {
    char buffer[32 * 1024];
    while (!stop) {
        fd_set reads;
        FD_ZERO(&reads);
        FD_SET(a, &reads);
        FD_SET(b, &reads);
        timeval timeout{0, 200'000};
#ifdef _WIN32
        const int ready = ::select(0, &reads, nullptr, nullptr, &timeout);
#else
        const int ready = ::select(static_cast<int>((std::max)(a, b)) + 1, &reads, nullptr, nullptr, &timeout);
#endif
        if (ready <= 0) continue;
        if (FD_ISSET(a, &reads)) {
            const auto got = ::recv(a, buffer, sizeof buffer, 0);
            if (got <= 0 || !send_bytes(b, buffer, static_cast<std::size_t>(got))) break;
        }
        if (FD_ISSET(b, &reads)) {
            const auto got = ::recv(b, buffer, sizeof buffer, 0);
            if (got <= 0 || !send_bytes(a, buffer, static_cast<std::size_t>(got))) break;
        }
    }
    std::lock_guard lock(mutex);
    for (auto* s : active) {
        if (*s != no_socket) shut_socket(*s);
    }
}

} // namespace

struct RelayBridge::Impl {
    RelayBridgeSettings settings;
    std::function<void(const std::string&)> log;
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::vector<Socket> sockets; // active relay and local sockets (stop shuts them)
    std::vector<std::thread> threads;

    void run_stream() {
        while (!stop) {
            const auto colon = settings.relay_address.rfind(':');
            if (colon == std::string::npos) return;
            const std::string host = settings.relay_address.substr(0, colon);
            const std::string port = settings.relay_address.substr(colon + 1);
            Socket relay = connect_to(host, port, 5'000, stop);
            if (relay == no_socket) {
                for (int i = 0; i < 10 && !stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            {
                std::lock_guard lock(mutex);
                sockets.push_back(relay);
            }
            const std::string line = "HOST " + settings.room + " " + settings.secret + "\n";
            const bool sent = send_all(relay, line);
            const std::string answer = sent ? read_line(relay) : std::string();
            if (answer != "OK") {
                if (!stop && !answer.empty() && log) {
                    static thread_local bool told = false;
                    if (!told) {
                        told = true;
                        log("relay: host stream refused: " + answer);
                    }
                }
                {
                    std::lock_guard lock(mutex);
                    std::erase(sockets, relay);
                }
                close_socket(relay);
                if (!stop) std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
            Socket local = connect_to("127.0.0.1", std::to_string(settings.local_port), 5'000, stop);
            if (local == no_socket) {
                {
                    std::lock_guard lock(mutex);
                    std::erase(sockets, relay);
                }
                close_socket(relay);
                if (!stop) std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
            {
                std::lock_guard lock(mutex);
                sockets.push_back(local);
            }
            std::vector<Socket*> active{&relay, &local};
            copy_both(relay, local, stop, active, mutex);
            {
                std::lock_guard lock(mutex);
                std::erase(sockets, relay);
                std::erase(sockets, local);
            }
            close_socket(relay);
            close_socket(local);
        }
    }
};

RelayBridge::RelayBridge() = default;

RelayBridge::~RelayBridge() { stop(); }

void RelayBridge::start(RelayBridgeSettings settings, std::function<void(const std::string&)> log) {
    stop();
    if (!network_ready() || settings.relay_address.empty() || settings.room.empty() || settings.local_port == 0) return;
    impl_ = std::make_unique<Impl>();
    impl_->settings = std::move(settings);
    impl_->log = std::move(log);
    const int count = std::clamp(impl_->settings.streams, 1, 32);
    impl_->threads.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) impl_->threads.emplace_back([impl = impl_.get()] { impl->run_stream(); });
}

void RelayBridge::stop() {
    if (!impl_) return;
    impl_->stop = true;
    {
        std::lock_guard lock(impl_->mutex);
        for (const auto s : impl_->sockets) {
            if (s != no_socket) shut_socket(s);
        }
    }
    for (auto& thread : impl_->threads) {
        if (thread.joinable()) thread.join();
    }
    {
        std::lock_guard lock(impl_->mutex);
        for (const auto s : impl_->sockets) {
            if (s != no_socket) close_socket(s);
        }
        impl_->sockets.clear();
    }
    impl_.reset();
}

} // namespace openrts::server
