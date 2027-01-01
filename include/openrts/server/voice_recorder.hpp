// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/net/wire.hpp>

namespace openrts::server {

// The voice recorded (the server's setting "Record the voice", 2026-12-06;
// docs/server.md, "Voice records"): each talk an Ogg Opus file of the frames
// as they came (no re-encoding: about 3 KB a second), named by its start and
// its speaker, and a table of the talks (talks.csv) with their times: the
// date, start and end by this computer's clock to the millisecond, the
// game's time, the speaker, a dispatcher or not, by radio (the station
// radio's channel named) or aloud, how
// many heard it, the frames lost, the frames the datagrams after them
// brought back (not among the lost). A frame lost on the way is written as
// a lost one (Opus conceals it), so the talk keeps its length.
class VoiceRecorder {
public:
    VoiceRecorder() = default;
    ~VoiceRecorder();
    VoiceRecorder(const VoiceRecorder&) = delete;
    VoiceRecorder& operator=(const VoiceRecorder&) = delete;

    // Records into `folder` (made at the first talk). Empty: nothing.
    void start(std::filesystem::path folder);
    [[nodiscard]] bool on() const noexcept { return !folder_.empty(); }
    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }

    // One frame of `speaker`'s talk (net::VoiceFrame's fields); `now` the
    // server's seconds, `game_time` the day's in the game, `heard` how many
    // got this frame; `talk` the talk's number (another: another talk),
    // `restored` the frame came out of a repeat (net::VoiceCollector's
    // frames, each once); `station` on the station radio's channel. Returns a line for the log when the folder could
    // not be made (once), else empty.
    std::string frame(std::uint32_t speaker, std::u16string_view nick, bool dispatcher, bool aloud, std::uint16_t sequence, bool last,
                      net::ByteView opus, double now, double game_time, std::uint32_t heard, std::uint8_t talk = 0, bool restored = false,
                      bool station = false);
    // Talks whose frames stopped a second ago ended (their end frame lost).
    void tick(double now);
    // Every talk ended (the server stops).
    void close();

    [[nodiscard]] std::uint32_t talks() const noexcept { return talks_; }

private:
    struct Talk {
        std::ofstream file;
        std::filesystem::path name;
        std::u16string nick;
        bool dispatcher = false;
        bool aloud = false;
        bool station = false; // on the station radio's channel
        std::uint32_t serial = 0, page = 0;
        std::uint64_t granule = 0; // the samples written (48 kHz)
        std::vector<net::Bytes> pending;
        std::uint16_t next = 0;
        std::uint8_t talk = 0;
        std::uint8_t toc = 0;
        std::chrono::system_clock::time_point started;
        double game_started = 0.0, last_at = 0.0;
        std::uint32_t frames = 0, lost = 0, restored = 0, heard = 0;
    };
    void begin(Talk& t, std::uint32_t speaker);
    void put(Talk& t, net::Bytes packet);
    void flush(Talk& t, bool end);
    void finish(std::uint32_t speaker);

    std::filesystem::path folder_;
    bool made_ = false, failed_ = false;
    std::ofstream table_;
    std::map<std::uint32_t, Talk> open_;
    std::uint32_t talks_ = 0, serials_ = 0;
};

// The CRC of an Ogg page (the polynomial 0x04C11DB7, not reflected), for
// the tests too.
[[nodiscard]] std::uint32_t ogg_crc(net::ByteView bytes) noexcept;

} // namespace openrts::server
