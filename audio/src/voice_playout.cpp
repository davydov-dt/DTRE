// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/audio/voice_playout.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace openrts::audio {

namespace {

constexpr double frame_s = 0.02;
// A frame late by so much has its place when it sounds 15 ms later still
// (the sound card's period and a little). The reserve is told with the
// frame's own 20 ms: three frames, 60 ms, are the third one's coming, 40 ms
// after the first.
constexpr double late_margin = 0.035;
constexpr double told_over = 0.02;
// The reserve is kept so long after it was last needed, then falls a frame
// every reserve_falls s.
constexpr double reserve_held = 10.0;
constexpr double reserve_falls = 5.0;
// A talk's earliest arrival is looked for over the last one to two of these.
constexpr double earliest_window = 5.0;
// The sound card's own period, taken from the stream at once.
constexpr double card_period = 0.01;
// The reserve is made longer when so much of it is missing, shorter when so
// much is over (s); between them it is left as it is.
constexpr double reserve_short = 0.005;
constexpr double reserve_over = 0.03;
// A hole longer than this is cut to it: Opus makes no more than that up.
constexpr std::int64_t made_up_most = 3;
// More than this in the stream: frames are left out, pause or not.
constexpr std::size_t behind_most = voice_rate;
constexpr std::size_t waiting_most = 100;
constexpr double never = 1.0e18;

} // namespace

int VoicePlayout::reserve() const noexcept {
    return std::clamp(static_cast<int>(std::ceil(need_ / frame_s - 0.01)), least_reserve, most_reserve);
}

void VoicePlayout::begin(const double now) {
    settle(now);
    waiting_.clear();
    end_.reset();
    going_ = true;
    over_ = placed_ = started_ = left_out_ = longer_ = false;
    held_ = true;
    heard_ = now;
    count_ = {};
    earliest_[0] = earliest_[1] = never;
    earliest_since_ = now;
    put_at_ = never;
}

// Where a number stands in the talk (it wraps at 65536: 21 minutes).
std::int64_t VoicePlayout::place(const std::uint16_t sequence) {
    if (!placed_) {
        placed_ = true;
        newest_ = 0x10000 + sequence;
        return newest_;
    }
    const auto at = newest_ + static_cast<std::int16_t>(sequence - static_cast<std::uint16_t>(newest_));
    newest_ = (std::max)(newest_, at);
    return at;
}

// How much later than the talk's earliest a frame came: the reserve it needs.
void VoicePlayout::measure(const std::int64_t at, const double now) {
    if (now - earliest_since_ > earliest_window) {
        earliest_[1] = std::exchange(earliest_[0], never);
        earliest_since_ = now;
    }
    const double offset = now - static_cast<double>(at) * frame_s;
    earliest_[0] = (std::min)(earliest_[0], offset);
    // Of frames that came together the first is the latest one.
    put_latest_ = now == put_at_ ? (std::max)(put_latest_, offset) : offset;
    put_at_ = now;
    const double late = put_latest_ - (std::min)(earliest_[0], earliest_[1]);
    const double wanted = (std::min)(late + late_margin, most_reserve * frame_s);
    if (wanted < need_ - frame_s) return;
    need_ = (std::max)(need_, wanted);
    needed_at_ = now;
}

void VoicePlayout::settle(const double now) {
    while (need_ > least_reserve * frame_s && now - needed_at_ > reserve_held) {
        need_ = (std::max)(need_ - frame_s, least_reserve * frame_s);
        needed_at_ += reserve_falls;
    }
}

void VoicePlayout::put(const std::uint16_t sequence, std::vector<std::uint8_t> opus, const bool restored, const double now) {
    if (opus.empty()) return;
    if (!going_) begin(now);
    heard_ = now;
    const auto at = place(sequence);
    measure(at, now);
    if (started_ && at < next_) return; // its place has played
    if (!started_ && (waiting_.empty() || at < next_)) next_ = at;
    waiting_.try_emplace(at, Waiting{std::move(opus), restored});
}

void VoicePlayout::end(const std::uint16_t sequence) {
    if (going_ && !end_) end_ = place(sequence);
}

void VoicePlayout::cut() {
    if (going_ && !end_) end_ = waiting_.empty() ? next_ : waiting_.rbegin()->first + 1;
}

// Once a main loop's frame: how often it comes, whether the stream ran dry.
void VoicePlayout::look(const Stream& stream, const double now) {
    if (!stream.playing && stream.queued == 0) held_ = true;
    if (now <= asked_) return;
    between_ = (std::max)((std::min)(now - asked_, 0.06), between_ * 0.98);
    asked_ = now;
    settle(now);
    if (going_ && now - heard_ > gone_after) cut();
}

// How long after the earliest a frame may come it should sound (s).
double VoicePlayout::wanted() const noexcept { return need_ - told_over; }

// The same as it is now: when the next frame would sound, against when it
// comes the earliest way.
double VoicePlayout::ahead(const Stream& stream, const double now) const noexcept {
    const double earliest = (std::min)(earliest_[0], earliest_[1]) + static_cast<double>(next_) * frame_s;
    return now + static_cast<double>(stream.queued) / voice_rate - earliest;
}

// A frame of a pause: far below the speech's loud ones.
bool VoicePlayout::pause(const float* samples) {
    double sum = 0.0;
    for (std::size_t i = 0; i < voice_frame; ++i) sum += static_cast<double>(samples[i]) * samples[i];
    const auto rms = static_cast<float>(std::sqrt(sum / static_cast<double>(voice_frame)));
    loud_ = rms > loud_ ? loud_ + (rms - loud_) * 0.5f : loud_ * 0.995f;
    return rms < (std::max)(0.003f, 0.15f * loud_);
}

std::optional<VoicePlayout::Piece> VoicePlayout::next(const Stream& stream, const double now, float* samples) {
    look(stream, now);
    const auto made_up = [&](const std::int64_t at) { return Piece{static_cast<std::uint16_t>(at), true}; };
    while (going_) {
        if (waiting_.empty()) {
            if (!end_) return std::nullopt;
            if (*end_ > next_) count_.lost += static_cast<std::uint32_t>(*end_ - next_);
            going_ = false;
            over_ = true;
            break;
        }
        const double reserve_now = ahead(stream, now);
        if (held_ && !end_ && waiting_.size() < waiting_most && reserve_now < wanted()) return std::nullopt;
        held_ = false;
        if (longer_) {
            // The pause a frame longer.
            longer_ = false;
            decoder_.conceal(nullptr, samples);
            return made_up(next_);
        }
        const auto first = waiting_.begin();
        if (auto hole = first->first - next_; hole > 0) {
            // Waited for as long as the stream has enough till the next look.
            const auto till_next = static_cast<std::size_t>((between_ + card_period) * voice_rate);
            if (!end_ && stream.playing && stream.queued > till_next && waiting_.size() < waiting_most) return std::nullopt;
            started_ = true;
            if (!end_ && reserve_now < wanted() - reserve_short) {
                // The reserve is short: made up, and waited for still.
                decoder_.conceal(nullptr, samples);
                return made_up(next_);
            }
            if (hole > made_up_most) {
                count_.lost += static_cast<std::uint32_t>(hole - made_up_most);
                next_ += hole - made_up_most;
                hole = made_up_most;
            }
            decoder_.conceal(hole == 1 ? &first->second.opus : nullptr, samples);
            ++count_.lost;
            return made_up(next_++);
        }
        const auto frame = std::move(first->second);
        waiting_.erase(first);
        started_ = true;
        const auto at = next_++;
        if (!decoder_.decode(frame.opus, samples)) {
            ++count_.lost;
            continue;
        }
        ++count_.frames;
        if (frame.restored) ++count_.restored;
        const bool still = pause(samples);
        if (stream.queued >= behind_most || (still && !left_out_ && reserve_now > wanted() + reserve_over)) {
            left_out_ = true;
            ++count_.left_out;
            continue;
        }
        left_out_ = false;
        longer_ = still && !end_ && reserve_now < wanted() - reserve_short;
        return Piece{static_cast<std::uint16_t>(at), false};
    }
    return std::nullopt;
}

bool VoicePlayout::feed(AudioEngine& engine, const AudioEngine::StreamId stream, const double now, const std::function<void(float*)>& heard) {
    float samples[voice_frame];
    engine.end_stream(stream, quiet(now));
    while (next({engine.stream_queued(stream), engine.stream_playing(stream)}, now, samples)) {
        heard(samples);
        engine.push_stream(stream, samples, voice_frame);
    }
    if (!std::exchange(over_, false)) return false;
    engine.end_stream(stream, true);
    return true;
}

} // namespace openrts::audio
