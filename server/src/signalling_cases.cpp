// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The cases people report of the interlocking's signals (signalling_cases.hpp).

#include "signalling_cases.hpp"

#include "signalling_files.hpp"

#include <openrts/core/core.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <utility>

namespace openrts::server {

namespace sg = signalling;
namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

constexpr std::size_t head_most = 16384; // a case's head stands in so much of its beginning
constexpr std::size_t list_most = 200;   // heads in one answer, the newest

[[nodiscard]] std::string file_name(const fs::path& path) {
    const auto u = path.filename().u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}
[[nodiscard]] bool case_name(const std::string& name) {
    return name.starts_with("case-") && name.ends_with(".json5") && name.size() < 80 &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos && name.find("..") == std::string::npos;
}
// The size of a folder's files and their number.
[[nodiscard]] std::uint64_t folder_size(const fs::path& folder) {
    std::uint64_t bytes = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        std::error_code e;
        if (entry.is_regular_file(e)) bytes += entry.file_size(e);
    }
    return bytes;
}

} // namespace

SignallingCases::SignallingCases(fs::path folder, const Options options) : folder_(std::move(folder)), options_(options), thread_([this] { work(); }) {}

SignallingCases::~SignallingCases() {
    {
        const std::scoped_lock lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

std::string SignallingCases::may_report(const std::string& who, const double now_s) {
    auto& reports = people_[who].reports;
    while (!reports.empty() && now_s - reports.front() > 3600.0) reports.pop_front();
    if (!reports.empty() && now_s - reports.back() < options_.report_every_s)
        return trf("too soon after the last one: in %d s", static_cast<int>(options_.report_every_s - (now_s - reports.back())) + 1);
    if (reports.size() >= options_.reports_an_hour) return tr("too many in an hour: the server writes no more of them now");
    reports.push_back(now_s);
    return {};
}

std::string SignallingCases::may_look(const std::string& who, const double now_s) {
    auto& person = people_[who];
    if (now_s - person.looked < options_.history_every_s) return tr("too often: wait a few seconds");
    person.looked = now_s;
    return {};
}

void SignallingCases::put(std::function<Done()> job) {
    {
        const std::scoped_lock lock(mutex_);
        jobs_.push_back(std::move(job));
    }
    wake_.notify_one();
}

void SignallingCases::work() {
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
        if (jobs_.empty()) return;
        const auto job = std::move(jobs_.front());
        jobs_.pop_front();
        lock.unlock();
        const auto began = std::chrono::steady_clock::now();
        auto done = job();
        done.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        lock.lock();
        done_.push_back(std::move(done));
    }
}

std::vector<SignallingCases::Done> SignallingCases::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(done_, {});
}

sg::CaseAnswer SignallingCases::write(sg::SignalCase one, std::uint64_t& bytes) {
    sg::CaseAnswer answer{.what = sg::CaseAsk::What::report};
    const auto kept = folder_size(folder_);
    if (kept >= options_.folder_bytes) {
        answer.error = trf("the server's folder of cases is full (%d MB): it takes no more until some are taken away", static_cast<int>(kept >> 20));
        return answer;
    }
    std::error_code ec;
    fs::create_directories(folder_, ec);
    const auto stem = "case-" + file_time();
    auto name = stem + ".json5";
    for (int n = 2; fs::exists(folder_ / name, ec); ++n) name = stem + "-" + std::to_string(n) + ".json5";
    const auto text = sg::write_case(one);
    std::ofstream out(folder_ / name, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    if (!out) {
        answer.error = trf("the case is not written: %s", core::path_text(folder_ / name).c_str());
        return answer;
    }
    bytes = text.size();
    one.head.file = name;
    one.head.bytes = bytes;
    known_[name] = std::move(one.head);
    answer.file = name;
    return answer;
}

std::vector<sg::CaseHead> SignallingCases::heads() {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder_, ec)) {
        std::error_code e;
        if (auto name = file_name(entry.path()); entry.is_regular_file(e) && case_name(name)) names.push_back(std::move(name));
    }
    std::erase_if(known_, [&](const auto& one) { return std::find(names.begin(), names.end(), one.first) == names.end(); });
    std::sort(names.begin(), names.end(), std::greater<>()); // named by their moment
    if (names.size() > list_most) names.resize(list_most);
    std::vector<sg::CaseHead> list;
    for (const auto& name : names) {
        auto it = known_.find(name);
        if (it == known_.end()) {
            std::ifstream in(folder_ / name, std::ios::binary);
            std::string text(head_most, '\0');
            in.read(text.data(), static_cast<std::streamsize>(text.size()));
            text.resize(static_cast<std::size_t>((std::max)(std::streamsize{0}, in.gcount())));
            sg::CaseHead head;
            if (!sg::read_case_head(text, head).empty()) continue;
            head.file = name;
            head.bytes = fs::file_size(folder_ / name, ec);
            it = known_.emplace(name, std::move(head)).first;
        }
        list.push_back(it->second);
    }
    return list;
}

void SignallingCases::report(const std::uint64_t ticket, sg::SignalCase one) {
    put([this, ticket, one = std::move(one)]() mutable {
        Done done{.ticket = ticket};
        done.answer = write(std::move(one), done.bytes);
        return done;
    });
}

void SignallingCases::list(const std::uint64_t ticket) {
    put([this, ticket] { return Done{.ticket = ticket, .answer = {.what = sg::CaseAsk::What::list, .cases = heads()}}; });
}

void SignallingCases::open(const std::uint64_t ticket, std::string file) {
    put([this, ticket, file = std::move(file)] {
        Done done{.ticket = ticket, .answer = {.what = sg::CaseAsk::What::open, .file = file}};
        std::ifstream in;
        if (case_name(file)) in.open(folder_ / file, std::ios::binary);
        if (in.is_open()) done.answer.text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (done.answer.text.empty()) done.answer.error = tr("the server has no such case any more");
        done.bytes = done.answer.text.size();
        return done;
    });
}

void SignallingCases::history(const std::uint64_t ticket, sg::SignalCase one) {
    put([ticket, one = std::move(one)] {
        Done done{.ticket = ticket, .answer = {.what = sg::CaseAsk::What::history, .file = one.head.time, .text = sg::write_case(one)}};
        done.bytes = done.answer.text.size();
        return done;
    });
}

void SignallingCases::run(const std::uint64_t ticket, std::function<std::string()> job) {
    put([ticket, job = std::move(job)] { return Done{.ticket = ticket, .answer = {.what = sg::CaseAsk::What::history, .text = job()}}; });
}

} // namespace openrts::server
