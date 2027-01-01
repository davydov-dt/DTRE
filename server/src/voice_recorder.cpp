// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/voice_recorder.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <system_error>

namespace openrts::server {

using ui::tr;
using ui::trf;

namespace {

constexpr std::uint32_t frame_samples = 960;  // 20 ms at 48 kHz
constexpr std::uint16_t pre_skip = 312;       // libopus's look-ahead at 48 kHz
constexpr std::size_t page_packets = 50;      // a page a second
constexpr std::uint32_t most_lost = 50;       // a gap longer than a second: a second of it
constexpr double talk_gone = 1.0;             // s without a frame: the talk ended

void le16(net::Bytes& out, const std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
}
void le32(net::Bytes& out, const std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void le64(net::Bytes& out, const std::uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void text(net::Bytes& out, const std::string_view s) { out.insert(out.end(), s.begin(), s.end()); }

// One Ogg page of whole packets (RFC 3533): flags 2 the first, 4 the last.
void write_page(std::ofstream& file, const std::uint32_t serial, const std::uint32_t sequence, const std::uint64_t granule,
                const std::uint8_t flags, const std::vector<net::Bytes>& packets) {
    net::Bytes page;
    text(page, "OggS");
    page.push_back(0);
    page.push_back(flags);
    le64(page, granule);
    le32(page, serial);
    le32(page, sequence);
    le32(page, 0); // the CRC, below
    net::Bytes lacing;
    for (const auto& p : packets) {
        std::size_t left = p.size();
        while (left >= 255) {
            lacing.push_back(255);
            left -= 255;
        }
        lacing.push_back(static_cast<std::uint8_t>(left));
    }
    page.push_back(static_cast<std::uint8_t>(lacing.size()));
    page.insert(page.end(), lacing.begin(), lacing.end());
    for (const auto& p : packets) page.insert(page.end(), p.begin(), p.end());
    const auto crc = ogg_crc(page);
    for (int i = 0; i < 4; ++i) page[22 + i] = static_cast<std::uint8_t>(crc >> (8 * i));
    file.write(reinterpret_cast<const char*>(page.data()), static_cast<std::streamsize>(page.size()));
}

std::tm local_time(const std::chrono::system_clock::time_point at) {
    const std::time_t t = std::chrono::system_clock::to_time_t(at);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    return local;
}

int milliseconds(const std::chrono::system_clock::time_point at) {
    return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count() % 1000);
}

std::string format_time(const char* format, const std::chrono::system_clock::time_point at) {
    const auto local = local_time(at);
    char out[64];
    std::strftime(out, sizeof out, format, &local);
    return out;
}

// hh:mm:ss.mmm by this computer's clock.
std::string clock_time(const std::chrono::system_clock::time_point at) {
    char ms[8];
    std::snprintf(ms, sizeof ms, ".%03d", milliseconds(at));
    return format_time("%H:%M:%S", at) + ms;
}

std::string game_clock(const double seconds) {
    const auto s = static_cast<long>(std::fmod(std::fmod(seconds, 86400.0) + 86400.0, 86400.0));
    char out[16];
    std::snprintf(out, sizeof out, "%02ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
    return out;
}

// A field of the table: quoted when it has to be.
std::string field(const std::string& s) {
    if (s.find_first_of(";\"\r\n") == std::string::npos) return s;
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + '"';
}

// A nick as a part of a file's name: what Windows does not take replaced.
std::u16string file_part(std::u16string_view nick) {
    std::u16string out;
    for (const auto c : nick) {
        const bool bad = c < 0x20 || c == u'<' || c == u'>' || c == u':' || c == u'"' || c == u'/' || c == u'\\' || c == u'|' ||
                         c == u'?' || c == u'*';
        out.push_back(bad ? u'_' : c);
    }
    while (!out.empty() && (out.back() == u'.' || out.back() == u' ')) out.pop_back();
    return out.empty() ? u"_" : out;
}

} // namespace

static std::string path_utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::uint32_t ogg_crc(const net::ByteView bytes) noexcept {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t r = i << 24;
            for (int j = 0; j < 8; ++j) r = (r & 0x80000000u) ? (r << 1) ^ 0x04C11DB7u : r << 1;
            t[i] = r;
        }
        return t;
    }();
    std::uint32_t crc = 0;
    for (const auto b : bytes) crc = (crc << 8) ^ table[((crc >> 24) ^ b) & 0xFF];
    return crc;
}

VoiceRecorder::~VoiceRecorder() { close(); }

void VoiceRecorder::start(std::filesystem::path folder) {
    close();
    folder_ = std::move(folder);
    made_ = failed_ = false;
    table_ = {};
}

std::string VoiceRecorder::frame(const std::uint32_t speaker, const std::u16string_view nick, const bool dispatcher, const bool aloud,
                                 const std::uint16_t sequence, const bool last, const net::ByteView opus, const double now,
                                 const double game_time, const std::uint32_t heard, const std::uint8_t talk, const bool restored,
                                 const bool station) {
    if (!on() || failed_) return {};
    auto it = open_.find(speaker);
    // Another talk (or from the radio to aloud): the one before ended
    // without its end frame.
    if (it != open_.end() && (it->second.talk != talk || (sequence == 0 && it->second.next != 0) || it->second.aloud != aloud)) {
        finish(speaker);
        it = open_.end();
    }
    if (it == open_.end()) {
        if (last || opus.empty()) return {};
        if (!made_) {
            std::error_code error;
            std::filesystem::create_directories(folder_, error);
            table_.open(folder_ / "talks.csv", std::ios::binary | std::ios::app);
            if (error || !table_) {
                failed_ = true;
                return trf("voice records: cannot write into %s: %s", path_utf8(folder_).c_str(),
                           error ? error.message().c_str() : "talks.csv");
            }
            made_ = true;
            table_ << "\xEF\xBB\xBF" << tr("date;start;end;seconds;game time;speaker;dispatcher;how;heard by;frames lost;file;frames restored") << "\r\n";
            table_.flush();
        }
        auto& t = open_[speaker];
        t.nick = nick;
        t.dispatcher = dispatcher;
        t.aloud = aloud;
        t.station = station;
        t.started = std::chrono::system_clock::now();
        t.game_started = game_time;
        t.next = sequence;
        t.talk = talk;
        t.toc = opus[0];
        begin(t, speaker);
        if (!t.file) {
            open_.erase(speaker);
            return {};
        }
        it = open_.find(speaker);
    }
    auto& t = it->second;
    t.last_at = now;
    t.heard = (std::max)(t.heard, heard);
    const auto gap = static_cast<std::uint16_t>(sequence - t.next);
    if (gap >= 0x8000) return {}; // late: its place is written already
    if (gap > 0) {
        // Lost on the way: as many lost frames (the TOC alone), Opus
        // conceals them on playing.
        for (std::uint32_t i = 0; i < (std::min)(static_cast<std::uint32_t>(gap), most_lost); ++i)
            put(t, net::Bytes{static_cast<std::uint8_t>(t.toc & 0xFC)});
        t.lost += gap;
    }
    t.next = static_cast<std::uint16_t>(sequence + 1);
    if (!opus.empty()) {
        t.toc = opus[0];
        put(t, net::Bytes(opus.begin(), opus.end()));
        ++t.frames;
        if (restored) ++t.restored;
    }
    if (last) finish(speaker);
    return {};
}

void VoiceRecorder::begin(Talk& t, const std::uint32_t speaker) {
    // <hh-mm-ss-mmm>_<nick>.opus; another the same millisecond: its speaker's id too.
    char stamp[32];
    std::snprintf(stamp, sizeof stamp, "%s-%03d_", format_time("%H-%M-%S", t.started).c_str(), milliseconds(t.started));
    std::u16string name;
    for (const char* c = stamp; *c; ++c) name.push_back(static_cast<char16_t>(*c));
    name += file_part(t.nick);
    t.name = std::filesystem::path(name + u".opus");
    std::error_code error;
    if (std::filesystem::exists(folder_ / t.name, error))
        t.name = std::filesystem::path(name + u"_" + net::from_utf8(std::to_string(speaker)) + u".opus");
    t.file.open(folder_ / t.name, std::ios::binary | std::ios::trunc);
    if (!t.file) return;
    t.serial = 0x6F52540Bu ^ (++serials_ * 2654435761u);
    // OpusHead and OpusTags (RFC 7845), a page each.
    net::Bytes head;
    text(head, "OpusHead");
    head.push_back(1); // version
    head.push_back(1); // mono
    le16(head, pre_skip);
    le32(head, 48000);
    le16(head, 0); // output gain
    head.push_back(0); // mapping family
    write_page(t.file, t.serial, t.page++, 0, 0x02, {head});
    const auto nick = net::to_utf8(t.nick);
    const auto date = format_time("%Y-%m-%dT%H:%M:%S", t.started);
    std::vector<std::string> comments = {
        "ARTIST=" + nick,
        "TITLE=" + nick + ' ' + format_time("%Y-%m-%d ", t.started) + clock_time(t.started),
        "DATE=" + date,
        "OPENRTS_GAME_TIME=" + game_clock(t.game_started),
        std::string("OPENRTS_DISPATCHER=") + (t.dispatcher ? "1" : "0"),
        std::string("OPENRTS_ALOUD=") + (t.aloud ? "1" : "0"),
    };
    if (!t.aloud) comments.push_back(std::string("OPENRTS_CHANNEL=") + (t.station ? "station" : "train"));
    net::Bytes tags;
    text(tags, "OpusTags");
    const std::string vendor = "openRTS server";
    le32(tags, static_cast<std::uint32_t>(vendor.size()));
    text(tags, vendor);
    le32(tags, static_cast<std::uint32_t>(comments.size()));
    for (const auto& c : comments) {
        le32(tags, static_cast<std::uint32_t>(c.size()));
        text(tags, c);
    }
    write_page(t.file, t.serial, t.page++, 0, 0x00, {tags});
}

void VoiceRecorder::put(Talk& t, net::Bytes packet) {
    // A page a second; the last one keeps at least one packet for its end.
    if (t.pending.size() >= page_packets) flush(t, false);
    t.pending.push_back(std::move(packet));
}

void VoiceRecorder::flush(Talk& t, const bool end) {
    if (t.pending.empty()) return;
    t.granule += t.pending.size() * frame_samples;
    write_page(t.file, t.serial, t.page++, t.granule, end ? 0x04 : 0x00, t.pending);
    t.pending.clear();
    t.file.flush();
}

void VoiceRecorder::finish(const std::uint32_t speaker) {
    const auto it = open_.find(speaker);
    if (it == open_.end()) return;
    auto& t = it->second;
    flush(t, true);
    t.file.close();
    const double seconds = t.granule > pre_skip ? static_cast<double>(t.granule - pre_skip) / 48000.0 : 0.0;
    const auto ended = t.started + std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::duration<double>(seconds));
    char length[32];
    std::snprintf(length, sizeof length, "%.2f", seconds);
    std::string length_text = length;
    if (ui::ui_language() == ui::UiLanguage::russian) std::replace(length_text.begin(), length_text.end(), '.', ',');
    if (table_) {
        table_ << format_time("%Y-%m-%d", t.started) << ';' << clock_time(t.started) << ';' << clock_time(ended) << ';' << length_text
               << ';' << game_clock(t.game_started) << ';' << field(net::to_utf8(t.nick)) << ';' << (t.dispatcher ? tr("yes") : tr("no"))
               << ';' << (t.aloud ? tr("aloud") : t.station ? tr("by the station radio") : tr("by radio")) << ';' << t.heard << ';' << t.lost << ';' << field(path_utf8(t.name)) << ';' << t.restored
               << "\r\n";
        table_.flush();
    }
    ++talks_;
    open_.erase(it);
}

void VoiceRecorder::tick(const double now) {
    std::vector<std::uint32_t> gone;
    for (const auto& [speaker, t] : open_)
        if (now - t.last_at > talk_gone) gone.push_back(speaker);
    for (const auto speaker : gone) finish(speaker);
}

void VoiceRecorder::close() {
    while (!open_.empty()) finish(open_.begin()->first);
    if (table_.is_open()) table_.close();
}

} // namespace openrts::server
