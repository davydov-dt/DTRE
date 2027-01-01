// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/autosave.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <exception>
#include <random>
#include <stdexcept>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/project/files.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::project {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using core::path_text;
using ui::tr;
using ui::trf;

namespace {

constexpr std::string_view format_name = "openrts.autosave";
constexpr const char* lock_name = "lock";

std::string hash_text(const std::string_view bytes) {
    const auto hash = core::hash128(bytes);
    char text[33];
    std::snprintf(text, sizeof text, "%016llx%016llx", static_cast<unsigned long long>(hash[1]), static_cast<unsigned long long>(hash[0]));
    return text;
}

// Written whole under a name of its own, on the disk to the last byte (the
// list written after it must not outlive it in a power cut), then named.
bool write_through(const fs::path& file, const std::string_view bytes) {
    auto temporary = file;
    temporary += ".tmp-1";
    bool ok = false;
#ifdef _WIN32
    const HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    ok = true;
    for (std::size_t at = 0; ok && at < bytes.size();) {
        const auto piece = static_cast<DWORD>((std::min)(bytes.size() - at, std::size_t{1} << 24));
        DWORD n = 0;
        ok = WriteFile(handle, bytes.data() + at, piece, &n, nullptr) != 0 && n > 0;
        at += n;
    }
    ok = ok && FlushFileBuffers(handle) != 0;
    CloseHandle(handle);
#else
    const int handle = ::open(temporary.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
    if (handle < 0) return false;
    ok = true;
    for (std::size_t at = 0; ok && at < bytes.size();) {
        const auto n = ::write(handle, bytes.data() + at, bytes.size() - at);
        ok = n > 0;
        if (ok) at += static_cast<std::size_t>(n);
    }
    ok = ok && ::fsync(handle) == 0;
    ok = ::close(handle) == 0 && ok;
#endif
    std::error_code ec;
    for (int attempt = 0; ok && attempt < 10; ++attempt) {
        if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(30));
        fs::rename(temporary, file, ec);
        if (!ec) return true;
    }
    fs::remove(temporary, ec);
    return false;
}

// The list first: what is left of it when the program ends here is no copy.
void remove_copy(const fs::path& folder) {
    std::error_code ec;
    if (fs::exists(folder / autosave_list_name, ec) && !remove_file(folder / autosave_list_name)) return;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        fs::remove_all(folder, ec);
        if (!fs::exists(folder, ec)) break;
    }
    // The last one: its folder too (not empty: it stays).
    fs::remove(folder.parent_path(), ec);
}

std::string unit_text(const AutosaveUnit& unit) {
    return "[" + json5::quote(unit.kind) + ", " + json5::quote(unit.name) + "]";
}

std::optional<AutosaveUnit> unit_of(const json5::Value& value) {
    if (!value.is_array() || value.items.size() != 2 || !value.items[0].is_string() || !value.items[1].is_string()) return std::nullopt;
    return AutosaveUnit{value.items[0].string, value.items[1].string};
}

// A stored file's name is a number: nothing else is opened.
bool stored_name(const std::string_view name) {
    return !name.empty() && name.size() < 20 && std::all_of(name.begin(), name.end(), [](const char c) { return c >= '0' && c <= '9'; });
}

enum class Read { whole, none, damaged, newer };

// A copy as its folder has it, each file as long and with the bytes its
// list says.
Read read_copy(const fs::path& folder, AutosaveCopy& copy, std::string& stamp) {
    const auto text = read_file_text(folder / autosave_list_name);
    if (!text.there) return Read::none;
    if (!text.text) return Read::damaged;
    const auto parsed = json5::parse(*text.text);
    if (!parsed.ok() || !parsed.value->is_object()) return Read::damaged;
    const auto& list = *parsed.value;
    const auto* format = list.find("format");
    const auto* version = list.find("version");
    if (!format || !format->is_string() || format->string != format_name || !version || !version->is_number()) return Read::damaged;
    if (version->number != autosave_version) return Read::newer;
    const auto* time = list.find("time");
    const auto* at = list.find("stamp");
    const auto* parts = list.find("parts");
    if (!time || !time->is_number() || !at || !at->is_string() || !parts || !parts->is_array()) return Read::damaged;
    copy.folder = folder;
    copy.time = static_cast<std::int64_t>(time->number);
    stamp = at->string;
    for (const auto& item : parts->items) {
        const auto* unit = item.find("unit");
        const auto* files = item.find("files");
        auto named = unit ? unit_of(*unit) : std::nullopt;
        if (!named || !files || !files->is_array()) return Read::damaged;
        AutosavePart part{.unit = std::move(*named)};
        if (const auto* note = item.find("note")) part.note = *note;
        for (const auto& one : files->items) {
            const auto* path = one.find("path");
            const auto* stored = one.find("stored");
            if (!path || !path->is_string()) return Read::damaged;
            AutosaveFile file{.path = path->string};
            if (stored) {
                const auto* size = one.find("size");
                const auto* hash = one.find("hash");
                if (!stored->is_string() || !stored_name(stored->string) || !size || !size->is_number() || !hash || !hash->is_string()) return Read::damaged;
                auto bytes = read_file_text(folder / stored->string);
                if (!bytes.text || static_cast<double>(bytes.text->size()) != size->number || hash_text(*bytes.text) != hash->string) return Read::damaged;
                file.bytes = std::move(*bytes.text);
            } else {
                file.removed = true;
            }
            part.files.push_back(std::move(file));
        }
        copy.parts.push_back(std::move(part));
    }
    if (const auto* ties = list.find("ties"); ties && ties->is_array())
        for (const auto& tie : ties->items) {
            std::vector<AutosaveUnit> units;
            for (const auto& item : tie.items)
                if (auto unit = unit_of(item)) units.push_back(std::move(*unit));
            copy.ties.push_back(std::move(units));
        }
    return Read::whole;
}

// The parts the project's files say already are left out, and those saved
// after the copy was taken.
void leave_out_saved(const Project& project, AutosaveCopy& copy, const std::string& stamp) {
    fs::file_time_type::duration::rep ticks = 0;
    std::from_chars(stamp.data(), stamp.data() + stamp.size(), ticks);
    const fs::file_time_type taken{fs::file_time_type::duration{ticks}};
    std::erase_if(copy.parts, [&](const AutosavePart& part) {
        bool same = !part.files.empty(), newer = false;
        for (const auto& file : part.files) {
            if (file.path.empty()) return false; // in no file of the project yet
            const auto path = project.root / core::utf8_path(file.path);
            const auto now = read_file_text(path);
            if (file.removed ? !now.there : now.text && *now.text == file.bytes) continue;
            same = false;
            std::error_code ec;
            const auto written = now.there ? fs::last_write_time(path, ec) : fs::file_time_type::min();
            newer = newer || (now.there && !ec && written > taken);
        }
        if (!same && newer) copy.newer.push_back(part.unit);
        return same || newer;
    });
}

std::string time_text(const std::int64_t time) {
    const auto at = static_cast<std::time_t>(time);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &at);
#else
    localtime_r(&at, &local);
#endif
    char text[40];
    std::strftime(text, sizeof text, "%d.%m.%Y %H:%M", &local);
    return text;
}

} // namespace

fs::path autosave_folder(const Project& project) { return project.library() / "Autosave"; }

AutosaveFound find_autosave(const Project& project, const fs::path& own) {
    AutosaveFound found;
    std::vector<fs::path> folders;
    std::error_code ec;
    for (auto it = fs::directory_iterator(autosave_folder(project), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code one;
        if (it->is_directory(one) && it->path() != own) folders.push_back(it->path());
    }
    struct Candidate {
        AutosaveCopy copy;
        std::string stamp;
    };
    std::vector<Candidate> whole;
    for (const auto& folder : folders) {
        auto lock = std::make_shared<FileLock>(folder / lock_name);
        if (!lock->held()) continue; // an editor that runs now has it
        Candidate candidate;
        switch (read_copy(folder, candidate.copy, candidate.stamp)) {
        case Read::none:
            lock.reset();
            remove_copy(folder);
            break;
        case Read::damaged:
            found.log.push_back(trf("Autosave: the copy in %s is damaged or not whole, the project opens as it was saved", path_text(folder).c_str()));
            found.old.push_back(folder);
            break;
        case Read::newer:
            found.log.push_back(trf("Autosave: the copy in %s is of another version of openRTS and is left alone", path_text(folder).c_str()));
            break;
        case Read::whole:
            candidate.copy.lock = std::move(lock);
            whole.push_back(std::move(candidate));
            break;
        }
    }
    std::sort(whole.begin(), whole.end(), [](const Candidate& a, const Candidate& b) { return a.copy.time > b.copy.time; });
    for (auto& candidate : whole) {
        if (found.copy) break; // asked about when the project is opened next
        leave_out_saved(project, candidate.copy, candidate.stamp);
        if (candidate.copy.parts.empty()) {
            found.log.push_back(trf("Autosave: all of the copy of %s was saved since", time_text(candidate.copy.time).c_str()));
            found.old.push_back(candidate.copy.folder);
        } else {
            found.copy = std::move(candidate.copy);
        }
    }
    return found;
}

AutosaveStore::AutosaveStore(const Project& project, std::string made_by) : project_(project), made_by_(std::move(made_by)) {
    std::random_device device;
    char name[9];
    std::snprintf(name, sizeof name, "%08x", static_cast<unsigned>(device()));
    folder_ = autosave_folder(project_) / name;
    thread_ = std::thread([this] { work(); });
}

AutosaveStore::~AutosaveStore() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void AutosaveStore::ask(Job job) {
    {
        const std::lock_guard lock(mutex_);
        jobs_.push_back(std::move(job));
    }
    wake_.notify_all();
}

void AutosaveStore::work() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    while (true) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            busy_ = busy_put_ = false;
            if (jobs_.empty()) idle_.notify_all();
            wake_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
            if (jobs_.empty()) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
            busy_ = true;
            busy_put_ = job.put;
        }
        job.run();
    }
}

void AutosaveStore::put(AutosaveUnit unit, const std::uint64_t version, Make make) {
    ask({.of_copy = true, .put = true, .run = [this, unit = std::move(unit), version, make = std::move(make)] {
             try {
                 write_part(unit, version, make);
             } catch (const std::exception& error) {
                 if (put_error_.empty()) put_error_ = error.what();
             }
         }});
}

void AutosaveStore::commit(std::vector<Entry> entries, std::vector<std::vector<AutosaveUnit>> ties) {
    // As of now: what is saved from here on is newer than it.
    const auto time = static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    const auto stamp = std::to_string(fs::file_time_type::clock::now().time_since_epoch().count());
    ask({.of_copy = true, .run = [this, entries = std::move(entries), ties = std::move(ties), time, stamp] {
             Done done{.error = std::exchange(put_error_, {})};
             if (done.error.empty()) {
                 try {
                     write_list(entries, ties, time, stamp);
                 } catch (const std::exception& error) {
                     done.error = error.what();
                 }
             }
             done.files = std::exchange(files_, 0);
             done.bytes = std::exchange(bytes_, 0);
             const std::lock_guard lock(mutex_);
             done_.push_back(std::move(done));
         }});
}

void AutosaveStore::forget() {
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(jobs_, [](const Job& job) { return job.of_copy; });
    }
    ask({.run = [this] {
             put_error_.clear();
             written_.clear();
             listed_.clear();
             files_ = bytes_ = 0;
             std::error_code ec;
             if (!lock_ && !fs::exists(folder_, ec)) return;
             // (Its list first, under the lock.)
             if (!remove_file(folder_ / autosave_list_name)) return;
             lock_.reset();
             remove_copy(folder_);
         }});
}

void AutosaveStore::remove(std::vector<fs::path> folders) {
    if (folders.empty()) return;
    ask({.run = [folders = std::move(folders)] {
             for (const auto& folder : folders) remove_copy(folder);
         }});
}

void AutosaveStore::look() {
    ask({.run = [this] {
             AutosaveFound found;
             try {
                 found = find_autosave(project_, folder_);
             } catch (const std::exception& error) {
                 found.log.push_back(error.what());
             }
             const std::lock_guard lock(mutex_);
             found_ = std::move(found);
         }});
}

std::vector<AutosaveStore::Done> AutosaveStore::take_done() {
    const std::lock_guard lock(mutex_);
    return std::exchange(done_, {});
}

std::optional<AutosaveFound> AutosaveStore::take_found() {
    const std::lock_guard lock(mutex_);
    return std::exchange(found_, std::nullopt);
}

std::size_t AutosaveStore::putting() const {
    const std::lock_guard lock(mutex_);
    return static_cast<std::size_t>(std::count_if(jobs_.begin(), jobs_.end(), [](const Job& job) { return job.put; })) + (busy_put_ ? 1 : 0);
}

bool AutosaveStore::idle() const {
    const std::lock_guard lock(mutex_);
    return jobs_.empty() && !busy_ && done_.empty() && !found_;
}

void AutosaveStore::wait() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [&] { return jobs_.empty() && !busy_; });
}

void AutosaveStore::write_part(const AutosaveUnit& unit, const std::uint64_t version, const Make& make) {
    const auto cannot = [&] { return std::runtime_error(trf("%s cannot be written", path_text(folder_).c_str())); };
    if (!lock_) {
        lock_ = std::make_unique<FileLock>(folder_ / lock_name);
        if (!lock_->held()) {
            lock_.reset();
            throw cannot();
        }
    }
    Written now{.version = version};
    for (auto& file : make()) {
        Written::Kept kept{.path = std::move(file.path), .size = file.bytes.size(), .removed = file.removed};
        if (!file.removed) {
            kept.stored = std::to_string(next_name_++);
            kept.hash = hash_text(file.bytes);
            if (!write_through(folder_ / kept.stored, file.bytes)) throw cannot();
            ++files_;
            bytes_ += file.bytes.size();
        }
        now.files.push_back(std::move(kept));
    }
    auto& held = written_[unit];
    std::swap(held, now);
    // Written since the last list and not wanted any longer.
    std::error_code ec;
    for (const auto& file : now.files)
        if (!file.removed && !listed_.contains(file.stored)) fs::remove(folder_ / file.stored, ec);
}

void AutosaveStore::write_list(const std::vector<Entry>& entries, const std::vector<std::vector<AutosaveUnit>>& ties, const std::int64_t time,
                               const std::string& stamp) {
    std::string text = "// What was not saved in the project (openRTS, docs/editor.md, \"Autosave\"). Written by the editor.\n{\n";
    text += "  format: " + json5::quote(format_name) + ",\n  version: " + std::to_string(autosave_version) + ",\n";
    text += "  made_by: " + json5::quote(made_by_) + ",\n";
    text += "  time: " + std::to_string(time) + ", // " + time_text(time) + "\n  stamp: " + json5::quote(stamp) + ",\n  parts: [\n";
    std::set<std::string> listed;
    std::set<AutosaveUnit> units;
    for (const auto& entry : entries) {
        const auto held = written_.find(entry.unit);
        if (held == written_.end() || held->second.version != entry.version) throw std::runtime_error(trf("%s cannot be written", entry.unit.name.c_str()));
        units.insert(entry.unit);
        text += "    { unit: " + unit_text(entry.unit) + ", ";
        if (!entry.note.is_null()) text += "note: " + json5::write(entry.note) + ", ";
        text += "files: [\n";
        for (const auto& file : held->second.files) {
            text += "        { path: " + json5::quote(file.path);
            if (file.removed) {
                text += ", removed: true },\n";
                continue;
            }
            text += ", stored: " + json5::quote(file.stored) + ", size: " + std::to_string(file.size) + ", hash: " + json5::quote(file.hash) + " },\n";
            listed.insert(file.stored);
        }
        text += "    ]},\n";
    }
    text += "  ],\n  ties: [\n";
    for (const auto& tie : ties) {
        text += "    [";
        for (std::size_t i = 0; i < tie.size(); ++i) text += (i ? ", " : "") + unit_text(tie[i]);
        text += "],\n";
    }
    text += "  ],\n}\n";
    if (!write_through(folder_ / autosave_list_name, text)) throw std::runtime_error(trf("%s cannot be written", path_text(folder_ / autosave_list_name).c_str()));
    std::error_code ec;
    for (const auto& stored : listed_)
        if (!listed.contains(stored)) fs::remove(folder_ / stored, ec);
    std::erase_if(written_, [&](const auto& item) {
        if (units.contains(item.first)) return false;
        for (const auto& file : item.second.files)
            if (!file.removed && !listed.contains(file.stored)) fs::remove(folder_ / file.stored, ec);
        return true;
    });
    listed_ = std::move(listed);
}

} // namespace openrts::project
