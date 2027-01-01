// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <openrts/net/v2/messages.hpp>
#include <openrts/tape/report.hpp>

namespace openrts::server {

// The speed recorders' tapes the drivers hand in (docs/tape.md, "Handed in
// for decoding"; docs/server.md): each comes in pieces as the zip of the
// tape and its journal (tape/archive.hpp), is kept in <data>/tapes and
// decoded on a thread of its own: the same rules as the game's tape window,
// <data>/tape-rules.json5 over the built-in ones. The driver is told what
// was found, the server's window lists it for its owner; the dispatchers are
// not told (the testers, 2026-12-30: the tape is the organiser's).
// Beside each zip its report (<name>.report.json5), so a server started
// again within a day lists it still.
class TapeDesk {
public:
    struct Entry {
        std::uint32_t id{};    // from 1, in the order they came
        std::string driver;    // his nick
        std::int64_t received{}; // the computer's clock, s since 1970
        std::uint32_t train_number{}; // the tape's, else his train's when he handed it in; 0 none
        std::string file;      // the zip's name in folder()
        tape::TapeReport report;
    };
    using Send = std::function<void(std::uint32_t user, const net::v2::TapeAnswer& answer)>;
    using Log = std::function<void(const std::string& line)>;

    // The zips together at most, free space left on the disk at least: past
    // either a tape is refused, none is ever deleted by the server.
    static constexpr std::uint64_t folder_most = 4ull << 30;
    static constexpr std::uint64_t disk_free_least = 1ull << 30;
    static constexpr std::size_t player_hour_most = 20; // tapes of one player in an hour
    static constexpr std::size_t waiting_most = 64;     // tapes to be decoded
    static constexpr std::int64_t listed_for = 24 * 3600;

    TapeDesk(std::filesystem::path folder, std::filesystem::path rules_file, Send send, Log log);
    ~TapeDesk();
    TapeDesk(const TapeDesk&) = delete;
    TapeDesk& operator=(const TapeDesk&) = delete;

    // Taken at all (`tapes on|off`, --no-tapes).
    void take(bool on) noexcept { on_ = on; }
    [[nodiscard]] bool taking() const noexcept { return on_; }

    // A piece from a player; `number` his train's now. `now`: s since the start.
    void part(std::uint32_t user, const std::string& nick, std::uint32_t number, const net::v2::TapePart& part, double now);
    // Those decoded since the last call: their drivers told.
    void step();
    // He is gone: what had not wholly come is dropped.
    void user_left(std::uint32_t user);
    // Every tape given so far decoded (the tests).
    void wait();

    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }
    [[nodiscard]] const std::filesystem::path& rules_file() const noexcept { return rules_file_; }
    // The oldest first.
    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return entries_; }
    [[nodiscard]] std::size_t waiting() const; // being decoded

private:
    struct Coming {
        std::uint32_t tape{};
        std::uint64_t total{}, next{};
        std::filesystem::path file;
        std::ofstream out;
        std::string nick;
        std::uint32_t number{};
    };
    struct Job {
        std::uint32_t user{}, tape{};
        std::filesystem::path file;
        std::string nick;
        std::uint32_t number{};
        // Done:
        std::string error;
        std::string name; // the tape's file
        tape::TapeReport report;
    };
    [[nodiscard]] std::string refusal(const net::v2::TapePart& part) const;
    void drop(std::uint32_t user);
    void refuse(std::uint32_t user, std::uint32_t tape, const std::string& nick, const std::string& why);
    void decode(Job& job) const;
    void finish(Job& job);
    void work();
    void read_kept();

    std::filesystem::path folder_, rules_file_;
    Send send_;
    Log log_;
    bool on_ = true;
    std::uint64_t kept_bytes_ = 0;
    std::uint32_t last_id_ = 0, parts_named_ = 0;
    std::vector<Entry> entries_;
    std::map<std::uint32_t, Coming> coming_;           // by the player
    std::map<std::string, std::deque<double>> begun_;  // by the nick: when each of his tapes began

    mutable std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<Job> jobs_, done_;
    bool working_ = false, stop_ = false;
    std::chrono::steady_clock::time_point stop_by_{}; // the tapes given are decoded till then
    std::thread thread_;
};

// The tapes as the console's `tapes` prints them: a line each, the newest
// first; one's findings by its id.
[[nodiscard]] std::string tapes_text(const TapeDesk& desk);
[[nodiscard]] std::string tape_text(const TapeDesk& desk, std::uint32_t id);

} // namespace openrts::server
