// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The copies of what is not saved yet (docs/editor.md, "Autosave"): what a
// save would write, kept in the project's Library/Autosave/<one a run of the
// editor>/ and never over the project's own files. Library is neither built,
// packed, watched nor given to git.
//
// A copy is whole once its list (copy.json5) is written, the last of all: the
// files it names have names of their own, so the copy before it stays as it
// was till the new list takes the old one's place.

#include <compare>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/project/file_lock.hpp>
#include <openrts/project/project.hpp>

namespace openrts::project {

// A file as a save would leave it.
struct AutosaveFile {
    std::string path; // in the project, '/' (one kept elsewhere: whole; none yet: "")
    std::string bytes;
    bool removed = false; // the save deletes it
};
// What is saved together: a scene, a tile of the ground with its images.
struct AutosaveUnit {
    std::string kind, name;
    auto operator<=>(const AutosaveUnit&) const = default;
};
struct AutosavePart {
    AutosaveUnit unit;
    core::json5::Value note; // what its editor has to know besides its files
    std::vector<AutosaveFile> files;
};
struct AutosaveCopy {
    std::filesystem::path folder;
    std::int64_t time = 0; // when it was taken, seconds since 1970
    std::vector<AutosavePart> parts;
    // Its parts saved after it: the project's files are left as they are.
    std::vector<AutosaveUnit> newer;
    // The parts one step of the undo changed together (their names).
    std::vector<std::vector<AutosaveUnit>> ties;
    std::shared_ptr<FileLock> lock; // no other editor offers it meanwhile
};
struct AutosaveFound {
    std::optional<AutosaveCopy> copy;       // the newest one with something in it the project's files do not have
    std::vector<std::filesystem::path> old; // those with nothing to give: all of it saved since, damaged
    std::vector<std::string> log;           // what is to be said of them, translated
};
// The copies other runs of the editor left. Those of an editor that runs now
// and of a newer openRTS are not touched; one without its list goes.
[[nodiscard]] AutosaveFound find_autosave(const Project& project, const std::filesystem::path& own = {});
[[nodiscard]] std::filesystem::path autosave_folder(const Project& project);
// The list's name, and the version of the copies this openRTS writes and reads.
inline constexpr const char* autosave_list_name = "copy.json5";
inline constexpr int autosave_version = 1;

// One run's copy: written, replaced and deleted on a thread of its own.
class AutosaveStore {
public:
    AutosaveStore(const Project& project, std::string made_by);
    ~AutosaveStore(); // what was asked for is done first; the copy stays

    // A part's files, made on the store's thread (from what `make` holds
    // itself); it throws when it cannot. The same version is kept from one
    // copy to the next: only what changed is put again.
    using Make = std::function<std::vector<AutosaveFile>()>;
    void put(AutosaveUnit unit, std::uint64_t version, Make make);
    struct Entry {
        AutosaveUnit unit;
        std::uint64_t version = 0;
        core::json5::Value note;
    };
    // The copy is these parts now, as they were put; the others go.
    void commit(std::vector<Entry> entries, std::vector<std::vector<AutosaveUnit>> ties);
    // No copy any longer: all is saved, or let go.
    void forget();
    // Another run's copy deleted.
    void remove(std::vector<std::filesystem::path> folders);
    // find_autosave(), but for this run's.
    void look();

    struct Done { // a commit's end
        std::string error; // "" the copy is whole; else the one before it stays
        std::size_t files = 0, bytes = 0; // written for it
    };
    [[nodiscard]] std::vector<Done> take_done();
    [[nodiscard]] std::optional<AutosaveFound> take_found();
    [[nodiscard]] std::size_t putting() const; // parts put and not written yet
    [[nodiscard]] bool idle() const;           // all asked for is done, its results taken
    void wait(); // till all asked for is done
    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }

private:
    struct Written {
        std::uint64_t version = 0;
        struct Kept {
            std::string path, stored, hash;
            std::size_t size = 0;
            bool removed = false;
        };
        std::vector<Kept> files;
    };
    struct Job {
        bool of_copy = false; // put, commit: a forget() drops those not begun
        bool put = false;
        std::function<void()> run;
    };
    void ask(Job job);
    void work();
    void write_part(const AutosaveUnit& unit, std::uint64_t version, const Make& make);
    void write_list(const std::vector<Entry>& entries, const std::vector<std::vector<AutosaveUnit>>& ties, std::int64_t time, const std::string& stamp);

    Project project_;
    std::string made_by_;
    std::filesystem::path folder_;

    mutable std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<Job> jobs_;
    bool busy_ = false, busy_put_ = false, stop_ = false;
    std::vector<Done> done_;
    std::optional<AutosaveFound> found_;

    // The thread's own.
    std::unique_ptr<FileLock> lock_;
    std::map<AutosaveUnit, Written> written_;
    std::set<std::string> listed_; // the files the list on the disk names
    std::uint64_t next_name_ = 1;
    std::string put_error_;
    std::size_t files_ = 0, bytes_ = 0;

    std::thread thread_;
};

} // namespace openrts::project
