// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The cases people report of the interlocking's signals (docs/server.md,
// "A wrong signal reported"; signalling/case_file.hpp): each written into
// <data>/signalling/cases on a thread of its own, a few at a time from one
// person, up to a size of the folder. Nothing is deleted there by itself.

#include <openrts/signalling/case_file.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openrts::server {

class SignallingCases {
public:
    struct Options {
        std::uint64_t folder_bytes = 256u << 20; // it takes no more cases above it
        double report_every_s = 15.0;            // one person's
        std::size_t reports_an_hour = 30;
        double history_every_s = 3.0; // and what a console asks to look at
    };
    SignallingCases(std::filesystem::path folder, Options options);
    ~SignallingCases(); // what was begun is written first
    SignallingCases(const SignallingCases&) = delete;
    SignallingCases& operator=(const SignallingCases&) = delete;

    // May `who` do it now (seconds of real time)? The answer is why not; empty: yes, and it is counted.
    // `who` is a key of the running server alone: it goes into no file.
    [[nodiscard]] std::string may_report(const std::string& who, double now_s);
    [[nodiscard]] std::string may_look(const std::string& who, double now_s);

    // Beside the server's step; the answers come by take(), with the ticket given.
    void report(std::uint64_t ticket, signalling::SignalCase one);
    void list(std::uint64_t ticket);
    void open(std::uint64_t ticket, std::string file);
    void history(std::uint64_t ticket, signalling::SignalCase one); // no file is made
    void run(std::uint64_t ticket, std::function<std::string()> job); // its text is the answer's

    struct Done {
        std::uint64_t ticket = 0;
        signalling::CaseAnswer answer;
        double ms = 0.0; // the job's
        std::uint64_t bytes = 0;
    };
    [[nodiscard]] std::vector<Done> take();
    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }

private:
    void work();
    void put(std::function<Done()> job);
    // The worker's alone.
    [[nodiscard]] signalling::CaseAnswer write(signalling::SignalCase one, std::uint64_t& bytes);
    [[nodiscard]] std::vector<signalling::CaseHead> heads();

    std::filesystem::path folder_;
    Options options_;
    struct Person {
        std::deque<double> reports; // of the last hour
        double looked = -1.0e9;
    };
    std::map<std::string, Person> people_;
    std::map<std::string, signalling::CaseHead> known_; // by file: a head is read once
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<Done()>> jobs_;
    std::vector<Done> done_;
    bool stop_ = false;
    std::thread thread_; // the last: it uses the others
};

} // namespace openrts::server
