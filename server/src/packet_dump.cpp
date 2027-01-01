// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/packet_dump.hpp>

#include <openrts/net/v2/messages.hpp>

#include <chrono>
#include <cstring>
#include <ctime>
#include <utility>

#include <openrts/core/core.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;
using ui::trf;

namespace {

constexpr std::uint16_t player_login = 0x4600;
constexpr std::uint16_t console_login = 0x4500;

// What the dump keeps the id and length of alone: the voice, the chat
// (openRTS's and RTS's messages: the journal keeps no text of them either),
// and what comes in as a login (a dispatcher's password).
bool body_kept(const std::uint16_t id, const bool incoming) {
    if (id == 0x45DE || id == 0x45DF || id == 0x4611) return false;
    return !incoming || (id != player_login && id != console_login);
}

std::int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void put(std::string& out, const void* data, std::size_t size) { out.append(static_cast<const char*>(data), size); }

std::string local_time(const char* format) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[48];
    std::strftime(text, sizeof text, format, &local);
    return text;
}

} // namespace

PacketDump::PacketDump(std::filesystem::path folder) : folder_(std::move(folder)) {}

PacketDump::~PacketDump() { stop(); }

bool PacketDump::start(std::filesystem::path file, std::string& error) {
    std::lock_guard lock(mutex_);
    if (active_) stop_locked(tr("a new dump began"));
    if (file.empty()) file = folder_ / (local_time("%Y-%m-%d_%H-%M-%S") + ".mpdump");
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    out_.open(file, std::ios::binary | std::ios::trunc);
    if (!out_) {
        error = trf("could not write %s", core::path_text(file).c_str());
        return false;
    }
    static constexpr char magic[8] = {'M', 'P', 'D', 'U', 'M', 'P', '1', '\0'};
    out_.write(magic, sizeof magic);
    file_ = std::move(file);
    first_ = file_;
    files_ = {file_};
    next_number_ = 2;
    active_ = true;
    bytes_ = sizeof magic;
    frames_ = 0;
    stopped_.clear();
    began_ns_ = now_ns();
    const auto text = "openRTS server " + std::string(core::version_text()) + ", " + local_time("%Y-%m-%d %H:%M:%S");
    frame(6, 0, 0, static_cast<std::uint32_t>(text.size() + 6), reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    return true;
}

void PacketDump::next_file_locked() {
    // <first>_2.mpdump, _3, ...: the next number free.
    const auto stem = first_.stem().u8string();
    const auto extension = first_.extension().u8string();
    std::filesystem::path next;
    std::error_code ec;
    for (;;) {
        const auto number = std::to_string(next_number_++);
        const auto name = stem + u8"_" + std::u8string(number.begin(), number.end()) + extension;
        next = first_.parent_path() / std::filesystem::path(name);
        if (!std::filesystem::exists(next, ec)) break;
    }
    const auto note = "continued in " + core::path_text(next);
    frame(6, 0, 0, static_cast<std::uint32_t>(note.size() + 6), reinterpret_cast<const std::uint8_t*>(note.data()), note.size(), true);
    out_.close();
    const auto previous = file_;
    out_.open(next, std::ios::binary | std::ios::trunc);
    if (!out_) {
        stopped_ = trf("the packet dump stopped: could not write %s", core::path_text(next).c_str());
        active_ = false;
        return;
    }
    static constexpr char magic[8] = {'M', 'P', 'D', 'U', 'M', 'P', '1', '\0'};
    out_.write(magic, sizeof magic);
    file_ = next;
    files_.push_back(next);
    bytes_ = sizeof magic;
    // Its times go on from the first file's start.
    const auto text = "openRTS server " + std::string(core::version_text()) + ", continued from " + core::path_text(previous);
    frame(6, 0, 0, static_cast<std::uint32_t>(text.size() + 6), reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), true);
    std::string deleted;
    while (files_.size() > keep_) {
        std::filesystem::remove(files_.front(), ec);
        if (!deleted.empty()) deleted += ", ";
        deleted += core::path_text(files_.front());
        files_.erase(files_.begin());
    }
    stopped_ = deleted.empty() ? trf("the packet dump reached %.0f MB, goes on in %s", static_cast<double>(limit_) / (1024.0 * 1024.0),
                                     core::path_text(next).c_str())
                               : trf("the packet dump reached %.0f MB, goes on in %s (its oldest file deleted: %s)",
                                     static_cast<double>(limit_) / (1024.0 * 1024.0), core::path_text(next).c_str(), deleted.c_str());
}

void PacketDump::stop(const std::string_view why) {
    std::lock_guard lock(mutex_);
    stop_locked(why);
}

void PacketDump::stop_locked(const std::string_view why) {
    if (!active_) return;
    // Nothing more but this last note, which no limit stops (a copy: `why`
    // may be stopped_).
    active_ = false;
    if (!why.empty()) {
        const std::string text(why);
        frame(6, 0, 0, static_cast<std::uint32_t>(text.size() + 6), reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), true);
    }
    out_.close();
}

bool PacketDump::active() const {
    std::lock_guard lock(mutex_);
    return active_;
}

std::filesystem::path PacketDump::file() const {
    std::lock_guard lock(mutex_);
    return file_;
}

std::uint64_t PacketDump::bytes() const {
    std::lock_guard lock(mutex_);
    return bytes_;
}

std::uint64_t PacketDump::frames() const {
    std::lock_guard lock(mutex_);
    return frames_;
}

void PacketDump::set_limit(const std::uint64_t bytes) {
    std::lock_guard lock(mutex_);
    limit_ = bytes;
}

void PacketDump::set_keep(const unsigned files) {
    std::lock_guard lock(mutex_);
    keep_ = files;
}

std::string PacketDump::take_stopped() {
    std::lock_guard lock(mutex_);
    return std::exchange(stopped_, {});
}

double PacketDump::seconds() const { return static_cast<double>(now_ns() - began_ns_) * 1e-9; }

void PacketDump::raw(const std::uint8_t kind, const ConnectionId connection, const std::uint8_t* data, const std::size_t size,
                     const bool closing) {
    if (!active_ && !closing) return;
    std::string head;
    const double t = seconds();
    const auto n = static_cast<std::uint32_t>(size);
    put(head, &t, sizeof t);
    put(head, &kind, 1);
    put(head, &connection, 4);
    put(head, &n, 4);
    out_.write(head.data(), static_cast<std::streamsize>(head.size()));
    if (size) out_.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    bytes_ += head.size() + size;
    ++frames_;
    if (closing) return;
    if (!out_) {
        stopped_ = trf("the packet dump stopped: could not write %s", core::path_text(file_).c_str());
        out_.close();
        active_ = false;
    } else if (bytes_ >= limit_ && keep_ > 0) {
        next_file_locked();
    } else if (bytes_ >= limit_) {
        stopped_ = trf("the packet dump stopped at its limit, %.0f MB: %s", static_cast<double>(limit_) / (1024.0 * 1024.0),
                       core::path_text(file_).c_str());
        stop_locked(stopped_);
    }
}

void PacketDump::frame(const std::uint8_t kind, const ConnectionId connection, const std::uint16_t id, const std::uint32_t length,
                       const std::uint8_t* body, const std::size_t body_size, const bool closing) {
    std::string data;
    data.reserve(6 + body_size);
    put(data, &id, 2);
    put(data, &length, 4);
    if (body_size) put(data, body, body_size);
    raw(kind, connection, reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), closing);
}

void PacketDump::received(const ConnectionId connection, const std::uint16_t id, const net::Bytes& body) {
    std::lock_guard lock(mutex_);
    if (!active_) return;
    const auto length = static_cast<std::uint32_t>(body.size() + 6);
    frame(0, connection, id, length, body.data(), body_kept(id, true) ? body.size() : 0);
}

void PacketDump::sent(const ConnectionId connection, const net::Bytes& bytes, const bool datagram) {
    std::lock_guard lock(mutex_);
    if (!active_) return;
    const std::uint8_t kind = datagram ? 4 : 1;
    // One frame per package: u16 id, u32 length counting its 6 bytes.
    std::size_t at = 0;
    while (at + 6 <= bytes.size()) {
        std::uint16_t id = 0;
        std::uint32_t length = 0;
        std::memcpy(&id, bytes.data() + at, 2);
        std::memcpy(&length, bytes.data() + at + 2, 4);
        if (length < 6 || at + length > bytes.size()) break;
        // The RTS login reply (0x4600) has no length field: as it went.
        if (id == player_login && length != bytes.size() - at) break;
        frame(kind, connection, id, length, bytes.data() + at + 6, body_kept(id, false) ? length - 6 : 0);
        at += length;
    }
    // What is no package of that shape (the RTS login reply, an error
    // code): as it went.
    if (at < bytes.size()) raw(kind, connection, bytes.data() + at, bytes.size() - at);
}

void PacketDump::message(const ConnectionId connection, const std::uint32_t type, const net::Bytes& body, const bool incoming) {
    std::lock_guard lock(mutex_);
    if (!active_) return;
    net::Bytes data;
    net::v2::put_varint(data, type);
    // A hello's body has a dispatcher's password: its type alone.
    if (!(incoming && type == static_cast<std::uint32_t>(net::v2::MessageType::hello))) data.insert(data.end(), body.begin(), body.end());
    raw(incoming ? 7 : 8, connection, data.data(), data.size());
}

void PacketDump::note(const ConnectionId connection, const std::string_view text) {
    std::lock_guard lock(mutex_);
    if (!active_) return;
    frame(6, connection, 0, static_cast<std::uint32_t>(text.size() + 6), reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

void DumpingTransport::send(const ConnectionId to, net::Bytes bytes) {
    dump_.sent(to, bytes);
    inner_.send(to, std::move(bytes));
}

void DumpingTransport::send_message(const ConnectionId to, const std::uint32_t type, net::Bytes body) {
    dump_.message(to, type, body, false);
    inner_.send_message(to, type, std::move(body));
}

void DumpingTransport::close(const ConnectionId to) {
    dump_.note(to, "closed by the server");
    inner_.close(to);
}

void DumpingTransport::drop(const ConnectionId to, net::Bytes last, const std::uint32_t type) {
    if (type != 0) dump_.message(to, type, last, false);
    else if (!last.empty()) dump_.sent(to, last);
    dump_.note(to, "dropped by the server (its queue with it)");
    inner_.drop(to, std::move(last), type);
}

bool DumpingTransport::send_datagram(const ConnectionId to, const net::Bytes& bytes) {
    const bool sent = inner_.send_datagram(to, bytes);
    if (sent) dump_.sent(to, bytes, true);
    return sent;
}

} // namespace openrts::server
