// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/tape_desk.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/tape/archive.hpp>
#include <openrts/tape/files.hpp>
#include <openrts/tape/journal.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iterator>
#include <system_error>

namespace openrts::server {
namespace {

namespace fs = std::filesystem;
using core::json5::Kind;
using core::json5::Value;
using net::v2::TapeAnswer;
using ui::tr;
using ui::trf;

constexpr std::string_view report_suffix = ".report.json5";

[[nodiscard]] std::int64_t clock_now() { return static_cast<std::int64_t>(std::time(nullptr)); }

// A nick as a part of a file's name: what Windows does not take replaced.
[[nodiscard]] std::string file_part(const std::string& nick) {
    std::string out;
    for (const char c : nick) out += static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ? '_' : c;
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    return out.empty() ? "_" : out;
}

Value text_value(std::string s) {
    Value v;
    v.kind = Kind::string;
    v.string = std::move(s);
    return v;
}

Value number_value(const double n) {
    Value v;
    v.kind = Kind::number;
    v.number = n;
    return v;
}

void remove_quietly(const fs::path& file) {
    std::error_code error;
    fs::remove(file, error);
}

} // namespace

TapeDesk::TapeDesk(fs::path folder, fs::path rules_file, Send send, Log log)
    : folder_(std::move(folder)), rules_file_(std::move(rules_file)), send_(std::move(send)), log_(std::move(log)) {
    read_kept();
}

TapeDesk::~TapeDesk() {
    {
        // The end of an evening: many hand theirs in and the server is
        // closed at once. What has come is still decoded, for a while.
        const std::lock_guard lock(mutex_);
        stop_ = true;
        stop_by_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    for (auto& job : done_) finish(job);
    for (const auto& job : jobs_) {
        log_(trf("tapes: %s: not taken (%s)", job.nick.c_str(), tr("the server stops")));
        remove_quietly(job.file);
    }
    while (!coming_.empty()) drop(coming_.begin()->first);
}

// The tapes of the last day a server before this one kept, and how much
// room all of them take; pieces left by one that ended suddenly are removed.
void TapeDesk::read_kept() {
    std::error_code error;
    const auto now = clock_now();
    std::vector<Entry> found;
    for (fs::directory_iterator it(folder_, error), end; !error && it != end; it.increment(error)) {
        std::error_code kind;
        if (!it->is_regular_file(kind)) continue;
        const auto name = tape::utf8(it->path().filename());
        if (name.ends_with(".part")) {
            remove_quietly(it->path());
            continue;
        }
        if (name.ends_with(tape::archive_suffix)) kept_bytes_ += it->file_size(kind);
        if (!name.ends_with(report_suffix)) continue;
        std::ifstream in(it->path(), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        const auto parsed = core::json5::parse(text);
        if (!parsed.ok() || !parsed.value->is_object()) continue;
        const auto word = [&](const char* key) {
            const auto* v = parsed.value->find(key);
            return v && v->is_string() ? v->string : std::string();
        };
        const auto whole = [&](const char* key) {
            const auto* v = parsed.value->find(key);
            return v && v->is_number() && std::isfinite(v->number) ? static_cast<std::int64_t>(std::clamp(v->number, 0.0, 1.0e12)) : 0;
        };
        Entry e{.driver = word("driver"), .received = whole("received"), .train_number = static_cast<std::uint32_t>(std::min<std::int64_t>(whole("number"), 0xFFFFFFFF)),
                .file = name.substr(0, name.size() - report_suffix.size())};
        if (now - e.received > listed_for || e.received > now + 60) continue;
        if (!tape::report_from(word("report"), e.report).empty()) continue;
        found.push_back(std::move(e));
    }
    std::sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) { return a.received != b.received ? a.received < b.received : a.file < b.file; });
    for (auto& e : found) {
        e.id = ++last_id_;
        entries_.push_back(std::move(e));
    }
}

std::string TapeDesk::refusal(const net::v2::TapePart& part) const {
    if (!on_) return tr("this server takes no tapes for decoding");
    if (part.total == 0) return tr("the tape holds no line");
    if (part.total > tape::archive_most) return tr("the tape is too long for the server");
    if (waiting() >= waiting_most) return tr("too many tapes wait for decoding: hand it in later");
    std::error_code error;
    fs::create_directories(folder_, error);
    const auto disk = fs::space(folder_, error);
    if (kept_bytes_ + part.total > folder_most || (!error && disk.available < disk_free_least + part.total)) return tr("no room for tapes on the server");
    return {};
}

void TapeDesk::refuse(const std::uint32_t user, const std::uint32_t tape, const std::string& nick, const std::string& why) {
    drop(user);
    log_(trf("tapes: %s: not taken (%s)", nick.c_str(), why.c_str()));
    send_(user, {.tape = tape, .state = TapeAnswer::State::refused, .text = why});
}

void TapeDesk::drop(const std::uint32_t user) {
    const auto it = coming_.find(user);
    if (it == coming_.end()) return;
    it->second.out.close();
    remove_quietly(it->second.file);
    coming_.erase(it);
}

void TapeDesk::user_left(const std::uint32_t user) { drop(user); }

void TapeDesk::part(const std::uint32_t user, const std::string& nick, const std::uint32_t number, const net::v2::TapePart& part, const double now) {
    auto it = coming_.find(user);
    if (part.offset == 0 && (it == coming_.end() || it->second.tape != part.tape)) {
        // Another one in place of the one coming: his to choose.
        drop(user);
        if (const auto why = refusal(part); !why.empty()) {
            refuse(user, part.tape, nick, why);
            return;
        }
        auto& times = begun_[nick];
        while (!times.empty() && now - times.front() > 3600.0) times.pop_front();
        if (times.size() >= player_hour_most) {
            refuse(user, part.tape, nick, tr("too many tapes in an hour: hand it in later"));
            return;
        }
        times.push_back(now);
        Coming c{.tape = part.tape, .total = part.total, .file = folder_ / (std::to_string(++parts_named_) + ".part"), .nick = nick, .number = number};
        c.out.open(c.file, std::ios::binary | std::ios::trunc);
        it = coming_.emplace(user, std::move(c)).first;
    }
    if (it == coming_.end() || it->second.tape != part.tape) return; // of one refused or dropped
    auto& c = it->second;
    // A piece come twice, or one after a piece lost: from where it is wanted.
    if (part.total != c.total || part.offset != c.next) {
        send_(user, {.tape = part.tape, .state = TapeAnswer::State::go_on, .next = c.next});
        return;
    }
    c.out.write(part.data.data(), static_cast<std::streamsize>(part.data.size()));
    c.next += part.data.size();
    if (!c.out) {
        const auto whose = c.nick; // `nick` comes with the first piece alone
        refuse(user, part.tape, whose, tr("the server cannot write the tape"));
        return;
    }
    if (c.next < c.total) {
        send_(user, {.tape = part.tape, .state = TapeAnswer::State::go_on, .next = c.next});
        return;
    }
    c.out.close();
    Job job{.user = user, .tape = part.tape, .file = c.file, .nick = c.nick, .number = c.number};
    coming_.erase(it);
    {
        const std::lock_guard lock(mutex_);
        jobs_.push_back(std::move(job));
        if (!thread_.joinable()) thread_ = std::thread([this] { work(); });
    }
    wake_.notify_one();
    send_(user, {.tape = part.tape, .state = TapeAnswer::State::taken, .next = part.total});
}

std::size_t TapeDesk::waiting() const {
    const std::lock_guard lock(mutex_);
    return jobs_.size() + (working_ ? 1 : 0);
}

void TapeDesk::wait() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return jobs_.empty() && !working_; });
}

void TapeDesk::work() {
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
        if (stop_ && (jobs_.empty() || std::chrono::steady_clock::now() >= stop_by_)) return;
        Job job = std::move(jobs_.front());
        jobs_.pop_front();
        working_ = true;
        lock.unlock();
        // A tape that breaks the reading costs that tape, not the server.
        try {
            decode(job);
        } catch (const std::exception& e) {
            job.error = e.what();
        }
        lock.lock();
        working_ = false;
        done_.push_back(std::move(job));
        if (jobs_.empty()) idle_.notify_all();
    }
}

// On the thread: the zip unpacked beside, read, its rules run.
void TapeDesk::decode(Job& job) const {
    const fs::path place = fs::path(job.file).replace_extension(".unpacked");
    const auto tape_file = tape::unpack_tape(job.file, place, job.error);
    if (tape_file) {
        const auto rules = tape::load_rules(rules_file_);
        if (auto report = tape::decode_tape(*tape_file, rules.rules, job.error)) job.report = std::move(*report);
        job.name = tape::utf8(tape_file->filename());
        remove_quietly(tape::journal_path(*tape_file));
        remove_quietly(*tape_file);
    }
    remove_quietly(place); // empty now
}

void TapeDesk::finish(Job& job) {
    if (!job.error.empty()) {
        remove_quietly(job.file);
        refuse(job.user, job.tape, job.nick, job.error);
        return;
    }
    // One handed in again (the answer lost, the button pressed twice): the
    // first one's report, the copy left out. With more written since: another.
    const auto same = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) {
        return e.driver == job.nick && e.report.tape == job.name && e.report.seconds == job.report.seconds &&
               std::abs(e.report.distance - job.report.distance) < 1.0;
    });
    if (same != entries_.end()) {
        remove_quietly(job.file);
        send_(job.user, {.tape = job.tape, .state = TapeAnswer::State::decoded, .text = tape::report_text(same->report)});
        return;
    }
    // <the tape's start>_<series>_<nick>_trainlog.zip; one of that name of an earlier day: with a number.
    auto base = tape::utf8(tape::archive_name(tape::from_utf8(job.name)));
    base.resize(base.size() - std::string_view(tape::archive_suffix).size());
    base += "_" + file_part(job.nick);
    std::error_code error;
    auto name = base + tape::archive_suffix;
    for (int k = 2; fs::exists(folder_ / tape::from_utf8(name), error) && k < 1000; ++k) name = base + "_" + std::to_string(k) + tape::archive_suffix;
    fs::rename(job.file, folder_ / tape::from_utf8(name), error);
    if (error) {
        remove_quietly(job.file);
        refuse(job.user, job.tape, job.nick, tr("the server cannot write the tape"));
        return;
    }
    kept_bytes_ += fs::file_size(folder_ / tape::from_utf8(name), error);
    Entry e{.id = ++last_id_, .driver = job.nick, .received = clock_now(), .train_number = job.report.train_number ? job.report.train_number : job.number,
            .file = name, .report = std::move(job.report)};
    const auto report = tape::report_text(e.report);
    {
        Value v;
        v.kind = Kind::object;
        v.members = {{"driver", text_value(e.driver)},
                     {"received", number_value(static_cast<double>(e.received))},
                     {"number", number_value(e.train_number)},
                     {"report", text_value(report)}};
        std::ofstream out(folder_ / tape::from_utf8(name + std::string(report_suffix)), std::ios::binary | std::ios::trunc);
        out << core::json5::write(v) << '\n';
    }
    log_(trf("tapes: %s, train %u: %s; %s; %s", e.driver.c_str(), static_cast<unsigned>(e.train_number), tape::report_figures(e.report).c_str(),
             tape::report_verdict(e.report).c_str(), name.c_str()));
    send_(job.user, {.tape = job.tape, .state = TapeAnswer::State::decoded, .text = report});
    entries_.push_back(std::move(e));
}

void TapeDesk::step() {
    std::deque<Job> done;
    {
        const std::lock_guard lock(mutex_);
        done.swap(done_);
    }
    for (auto& job : done) finish(job);
}

std::string tapes_text(const TapeDesk& desk) {
    std::string out = desk.taking() ? trf("the drivers' tapes: %zu, into %s", desk.entries().size(), tape::utf8(desk.folder()).c_str())
                                    : std::string(tr("this server takes no tapes for decoding"));
    if (const auto waiting = desk.waiting(); waiting > 0) out += ", " + trf("being decoded: %zu", waiting);
    for (auto e = desk.entries().rbegin(); e != desk.entries().rend(); ++e) {
        out += '\n';
        out += trf("  %u  %s  %s, train %u: %s; %s", static_cast<unsigned>(e->id), tape::received_text(e->received).c_str(), e->driver.c_str(),
                   static_cast<unsigned>(e->train_number), tape::report_figures(e->report).c_str(), tape::report_verdict(e->report).c_str());
    }
    return out;
}

std::string tape_text(const TapeDesk& desk, const std::uint32_t id) {
    for (const auto& e : desk.entries()) {
        if (e.id != id) continue;
        std::string out = trf("%s, train %u: %s; %s", e.driver.c_str(), static_cast<unsigned>(e.train_number), tape::report_figures(e.report).c_str(),
                              tape::report_verdict(e.report).c_str());
        out += '\n' + e.file;
        for (const auto& f : e.report.findings) {
            out += "\n  " + (f.clock >= 0 ? tape::clock_text(f.clock) + "  " : std::string());
            if (f.weight == tape::Severity::violation) out += "! ";
            out += f.place + ", " + f.rule + (f.value.empty() ? "" : " (" + f.value + ")") + ": " + f.text;
        }
        if (e.report.left_out > 0) out += "\n  " + trf("and %u more", static_cast<unsigned>(e.report.left_out));
        return out;
    }
    return trf("no tape %u", static_cast<unsigned>(id));
}

} // namespace openrts::server
