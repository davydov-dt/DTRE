// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/archive.hpp>

#include <openrts/core/zip_archive.hpp>
#include <openrts/tape/files.hpp>
#include <openrts/tape/journal.hpp>
#include <openrts/ui/text.hpp>

#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>

namespace openrts::tape {
namespace {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

[[nodiscard]] std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// A name as the game gives one: no folder, no drive, nothing Windows refuses.
[[nodiscard]] bool plain_name(const std::string_view name) {
    if (name.empty() || name.size() > 200 || name.front() == '.') return false;
    for (const char c : name)
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) return false;
    return true;
}

} // namespace

bool is_archive(const fs::path& file) { return utf8(file.filename()).ends_with(".zip"); }

fs::path archive_name(const fs::path& tape) {
    auto name = utf8(tape.filename());
    const std::string_view suffix = tape_suffix;
    if (name.ends_with(suffix)) name.resize(name.size() - suffix.size());
    return from_utf8(name + archive_suffix);
}

bool pack_tape(const fs::path& tape, const fs::path& archive, std::string& error) {
    const auto lines = read_file(tape);
    if (!lines) {
        error = trf("The file cannot be read: %s", utf8(tape).c_str());
        return false;
    }
    core::ZipWriter zip(archive);
    (void)zip.add(utf8(tape.filename()), *lines, {});
    const auto beside = journal_path(tape);
    if (const auto journal = read_file(beside)) (void)zip.add(utf8(beside.filename()), *journal, {});
    if (zip.ok() && zip.finish()) return true;
    error = zip.error();
    return false;
}

std::optional<fs::path> unpack_tape(const fs::path& archive, const fs::path& folder, std::string& error) {
    const auto zip = core::ZipReader::open(archive, error);
    if (!zip) return std::nullopt;
    const core::ZipEntry* tape = nullptr;
    for (const auto& entry : zip->entries())
        if (entry.name.ends_with(tape_suffix) && plain_name(entry.name)) {
            tape = &entry;
            break;
        }
    if (!tape) {
        error = tr("no tape in the archive");
        return std::nullopt;
    }
    const auto journal_name = utf8(journal_path(from_utf8(tape->name)));
    const core::ZipEntry* journal = nullptr;
    for (const auto& entry : zip->entries())
        if (entry.name == journal_name) journal = &entry;
    if (tape->size > archive_tape_most || (journal && journal->size > archive_journal_most)) {
        error = tr("the tape in the archive is too long");
        return std::nullopt;
    }
    std::error_code made;
    fs::create_directories(folder, made);
    const auto put = [&](const core::ZipEntry& entry) {
        const auto bytes = zip->read(entry, error);
        if (!bytes) return false;
        std::ofstream out(folder / from_utf8(entry.name), std::ios::binary | std::ios::trunc);
        out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
        out.close();
        if (out) return true;
        error = trf("the file cannot be written: %s", utf8(folder / from_utf8(entry.name)).c_str());
        return false;
    };
    if (!put(*tape) || (journal && !put(*journal))) return std::nullopt;
    return folder / from_utf8(tape->name);
}

} // namespace openrts::tape
