// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The start menu's updates: the latest release of openRTS on GitHub (not the
// nightly pre-release), its archive downloaded, checked (SHA-256) and laid
// over the program's folder, then the menu started again.
//
// The folder's files the archive has are replaced: each old one is first
// renamed to <name>.old (Windows lets a running exe or a loaded DLL be
// renamed, not overwritten) and deleted at the next start. Files the archive
// does not have (portable.txt, a user's own) are left alone; the settings
// live in %LOCALAPPDATA%\openRTS anyway.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace openrts::update {

// Where the releases come from.
inline constexpr std::string_view latest_release_url = "https://api.github.com/repos/SmileDoge/openRTS/releases/latest";
// The release page (no API: GitHub's API allows an address 60 asks an
// hour, players behind one address ran out, HTTP 403; 2026-11-28).
inline constexpr std::string_view latest_release_page = "https://github.com/SmileDoge/openRTS/releases/latest";
// The archive CI makes: openRTS-windows-x64-<tag>.zip.
inline constexpr std::string_view archive_prefix = "openRTS-windows-x64";

struct Version {
    int major = 0, minor = 0, patch = 0;
    auto operator<=>(const Version&) const = default;
};
// "v0.5.1", "0.5.1" (a suffix after the numbers is ignored).
[[nodiscard]] std::optional<Version> parse_version(std::string_view text);

// What a version changed, from CHANGELOG.md ("## vX.Y.Z — title"): its
// "### Коротко" list, the bold "В игре" / "Технически" headings; without
// one, each subsection's heading and items. The text keeps its marks
// (**...**, `...`) for the menu to show.
struct ChangeLine {
    enum class Kind { heading, item, subitem, paragraph };
    Kind kind = Kind::item;
    std::string text;
};
struct VersionChanges {
    std::string tag;   // v0.54.3
    std::string title; // after the dash; empty for "в работе" (not out yet)
    bool released = true;
    std::vector<ChangeLine> lines;
};
// Every version's section, in the file's order (the newest first).
[[nodiscard]] std::vector<VersionChanges> parse_changelog(std::string_view text);
// The released ones newer than `after` (none: from the first) and not newer
// than `upto` (none: to the last).
[[nodiscard]] std::vector<VersionChanges> changes_between(const std::vector<VersionChanges>& all, std::optional<Version> after,
                                                          std::optional<Version> upto);
// A release's CHANGELOG.md, at its tag (raw files: not the API's limit).
[[nodiscard]] std::string changelog_url(std::string_view tag);

struct Release {
    std::string tag;           // v0.5.2
    std::string title;         // openRTS v0.5.2
    std::string page;          // the release's page
    std::string summary;       // the first paragraph of its "What's new"
    std::string archive_name;  // openRTS-windows-x64-v0.5.2.zip
    std::string archive_url;
    std::uint64_t archive_size = 0;
    std::string sha256;        // lowercase hex: the asset's digest, else empty
    std::string sha256_url;    // the archive's .sha256 asset, else empty
    // A newer one's changes since this build (its CHANGELOG), else empty.
    std::vector<VersionChanges> changes;
};
// GitHub's release JSON (REST: releases/latest). Without a Windows archive
// (the release made, its asset not uploaded yet) it is an error.
[[nodiscard]] std::optional<Release> parse_release(std::string_view json, std::string& error);
// The latest release from its page's HTML (the tag in its canonical
// address): the archive by CI's name, its size and summary unknown.
[[nodiscard]] std::optional<Release> release_from_page(std::string_view html, std::string& error);
// The first paragraph after "### Что нового / What's new" in a release's text
// (.github/scripts/release-notes.sh puts the CHANGELOG section there).
[[nodiscard]] std::string release_summary(std::string_view body);

// A disk short of room for an update: `needed` bytes on `drive` ("C:", a
// mounted folder's or a network share's path), `available` there.
struct DiskRoom {
    std::string drive;
    std::uint64_t needed = 0, available = 0;
};
// Each disk keeps this much free besides what the update writes (the
// system's own files, the clusters' rounding).
inline constexpr std::uint64_t disk_reserve = 64ull << 20;
// The disk short of room, else nullopt: `archive` bytes still to be written
// into `work`, `unpacked` into `folder` (the new files lie beside the old
// ones until the next start); one disk for both needs their sum. A disk
// whose free space cannot be read is taken to have room.
[[nodiscard]] std::optional<DiskRoom> short_of_room(const std::filesystem::path& work, std::uint64_t archive,
                                                    const std::filesystem::path& folder, std::uint64_t unpacked);
// "N MB needed on drive C:, M MB free" in the interface's language (tr).
[[nodiscard]] std::string room_text(const DiskRoom& room);

// Why `file` could not be written, in the interface's language (tr): its
// disk full ("no room left on drive C:"), else the system's `reason`; the
// file named either way.
[[nodiscard]] std::string cannot_write(const std::filesystem::path& file, bool disk_full, const std::string& reason);

// A file the update writes (the archive, an unpacked file). The first
// failure stops it; failure() then says why (cannot_write: a full disk is
// told by the system's error, ERROR_DISK_FULL / ERROR_HANDLE_DISK_FULL /
// ENOSPC, not taken for a cancel).
class FileWriter {
public:
    explicit FileWriter(const std::filesystem::path& file);
    ~FileWriter();
    FileWriter(const FileWriter&) = delete;
    FileWriter& operator=(const FileWriter&) = delete;
    // False once anything failed.
    bool write(const char* data, std::size_t size);
    // Closes the file; false when that or anything before failed.
    bool finish();
    [[nodiscard]] const std::string& failure() const noexcept { return failure_; }

private:
    void fail(bool disk_full, const std::string& reason);
    std::filesystem::path file_;
    void* handle_ = nullptr; // Windows: its HANDLE; elsewhere a std::FILE*
    std::string failure_;
};

// Lays the archive over `folder`. CI's archive has one folder inside it; its
// files are taken relative to it. Every file is unpacked next to its place
// first (<name>.new, its CRC checked), and only then are the old ones renamed
// to <name>.old and the new ones put in; on a failure the old ones go back.
// The .old files are added to `old_list` (one path a line, UTF-8). An archive
// without openrts_game.exe, or with a path leaving the folder, is refused; so
// is one whose files do not fit on the folder's disk (short_of_room), before
// anything is unpacked.
[[nodiscard]] bool install_archive(const std::filesystem::path& archive, const std::filesystem::path& folder,
                                   const std::filesystem::path& old_list, std::string& error);
// Deletes the files `old_list` names; those still in use stay listed.
void remove_old_files(const std::filesystem::path& old_list);
// A file can be made in `folder` (not Program Files without the rights).
[[nodiscard]] bool folder_writable(const std::filesystem::path& folder);
// A build folder of the sources (a CMakeCache.txt up to three levels above):
// told of a release, never replaced by it.
[[nodiscard]] bool development_build(const std::filesystem::path& folder);

// The network (Windows: WinHTTP, the system's proxy; elsewhere they fail).
// HTTPS only; redirects are followed.
[[nodiscard]] std::optional<std::string> http_get(const std::string& url, std::string& error);
// `done` counts the bytes written; `cancel` stops it (the file removed). A
// file not written is told as such (FileWriter), never as a cancel.
[[nodiscard]] bool download(const std::string& url, const std::filesystem::path& file, std::atomic<std::uint64_t>& done,
                            const std::atomic<bool>& cancel, std::string& error);
// Lowercase hex; empty when the file cannot be read.
[[nodiscard]] std::string sha256_of_file(const std::filesystem::path& file);
// Starts `exe` with `arguments` (the caller then closes).
bool start_process(const std::filesystem::path& exe, const std::string& arguments);

// The menu's side: a check and an update on a thread of their own, read by
// the menu each frame.
class Updater {
public:
    enum class Stage {
        idle,
        checking,
        up_to_date,  // the latest release is not newer
        available,   // release() is newer than this build
        downloading, // progress()
        installing,
        installed,   // the menu should start again
        failed,      // error()
    };
    struct Status {
        Stage stage = Stage::idle;
        std::optional<Release> release;
        std::string error;  // failed: what failed, in English (the menu's tr() key)
        // And why: the system's message, an HTTP code; a file not written or
        // a disk short of room already in the interface's language.
        std::string detail;
        std::uint64_t done = 0, total = 0; // downloading
    };

    Updater() = default;
    ~Updater();
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;

    // Asks GitHub for the latest release, against `current` (core::version()).
    void check(std::string current);
    // Downloads release() into `work` (a folder of its own), checks it and
    // lays it over `folder`; the .old files go to `old_list`. First the room
    // (short_of_room): the archive, and twice its size unpacked (its files'
    // own sizes once it is downloaded); short of it, failed at once.
    void install(std::filesystem::path folder, std::filesystem::path work, std::filesystem::path old_list);
    void cancel() noexcept { cancel_ = true; }
    [[nodiscard]] Status status() const;
    [[nodiscard]] bool busy() const;

private:
    void join();
    void set_stage(Stage stage, std::string error = {}, std::string detail = {});

    mutable std::mutex mutex_;
    Status status_;
    std::thread worker_;
    std::atomic<std::uint64_t> done_{0};
    std::atomic<bool> cancel_{false};
};

} // namespace openrts::update
