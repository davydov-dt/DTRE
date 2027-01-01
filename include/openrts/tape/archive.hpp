// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

// A tape with its brake journal as one file (docs/tape.md, "Handed in for
// decoding"): a zip of the two under their own names. The game hands a
// tape in to the server so, the server keeps it so, openrts-tape opens it.
namespace openrts::tape {

inline constexpr const char* archive_suffix = "_trainlog.zip";

// What is taken from another computer: the zip, the tape and the journal in
// it. A tape is about 1 MB an hour, its journal 5, the zip of both a tenth.
inline constexpr std::uint64_t archive_most = 24ull << 20;
inline constexpr std::uint64_t archive_tape_most = 48ull << 20;
inline constexpr std::uint64_t archive_journal_most = 192ull << 20;

[[nodiscard]] bool is_archive(const std::filesystem::path& file);

// "..._trainlog_rts.txt": "..._trainlog.zip".
[[nodiscard]] std::filesystem::path archive_name(const std::filesystem::path& tape);

// The tape and, when it lies beside it, its journal into `archive`.
bool pack_tape(const std::filesystem::path& tape, const std::filesystem::path& archive, std::string& error);

// The tape's file unpacked into `folder` (made when missing) with its
// journal beside it; nothing and why when the archive is no tape's. Only
// the two are written, under plain names, within the bounds above: the
// archive may be anybody's.
[[nodiscard]] std::optional<std::filesystem::path> unpack_tape(const std::filesystem::path& archive, const std::filesystem::path& folder,
                                                               std::string& error);

} // namespace openrts::tape
