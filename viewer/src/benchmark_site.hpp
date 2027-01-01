// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The benchmark's site (docs/benchmark.md, "The site"; services/bench-site):
// a result sent there only when the player presses the launcher's button,
// its page's link and its delete key kept beside the result, and the result
// deleted from the site with that key. Sent: the upload made of the
// result's JSON (openrts-bench-upload/1: the numbers, the computer's parts,
// the settings, each part's frame times in bins of a fraction of a second
// instead of every frame), gzip-packed, and the nick when one was typed.
// The frames themselves stay in the result's files on this computer.
// Nothing else: no name, no paths, nothing of the computer but what the
// JSON says.

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace openrts::viewer {

inline constexpr std::string_view benchmark_site_default = "https://bench.openrts.dev";
// The site takes at most this much JSON (services/bench-site/src/validate.js);
// what the game makes is far less (a full run of 6 x 40 s about 50 KB).
inline constexpr std::size_t benchmark_site_most_bytes = 256u << 10;
inline constexpr std::string_view benchmark_upload_format = "openrts-bench-upload/1";
// A bin's length: the shortest of these that gives a part at most
// benchmark_upload_most_bins bins (a 40 s part 0.25 s, a 90 s run 0.5 s).
inline constexpr double benchmark_upload_bin_seconds[] = {0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0};
inline constexpr std::size_t benchmark_upload_most_bins = 300;

// The upload made of a result's JSON (openrts-bench/2, as
// write_benchmark_files writes it): the same keys, "format" the upload's,
// each part's "frames" replaced by "series" (in its place): bin_s and, a bin
// each, frames (the count), min_ms, max_ms, mean_ms, cpu_ms, gpu_ms (the
// mean over the frames it was read in; null: none), gpu_frames, loading (the
// frames with an upload or a compile). A frame is in the bin of its end;
// an empty bin's times are null. Times rounded to 0.01 ms. Plain JSON;
// nullopt and why when the file is not a result the game wrote.
[[nodiscard]] std::optional<std::string> benchmark_upload_json(std::string_view result_json, std::string* error = nullptr);
// The nick's most characters (the site cuts it there too).
inline constexpr std::size_t benchmark_nick_most = 32;

// The site's address: `given` (the launcher's --bench-site) when there,
// else the OPENRTS_BENCH_SITE environment variable, else the default; no
// slash at its end.
[[nodiscard]] std::string benchmark_site_address(std::string_view given = {});
// Its host as shown on the button: "bench.openrts.dev", "127.0.0.1:8787".
[[nodiscard]] std::string benchmark_site_host(std::string_view address);

// A result on the site: its link kept in the result's text file
// (bench-....txt) as site, site_id, site_url; the key that deletes it kept
// apart, in a folder of keys (benchmark_site_keys_folder()), one file a
// result: people send each other result files, and whoever has the key can
// delete the result.
struct BenchmarkUpload {
    std::string site;         // the address it was sent to
    std::string id;           // "2026-12-20-k7x2q"
    std::string url;          // its page
    std::string delete_token; // the key that deletes it (the site keeps only its hash); empty: not on this computer
};
// benchmark_site_keys/ in user_data_directory().
[[nodiscard]] std::filesystem::path benchmark_site_keys_folder();
// The result's link, with its key when the keys folder has it. An older
// game kept the key in the result's text file (site_delete_token): read,
// it moves to the keys folder and leaves the text file.
[[nodiscard]] std::optional<BenchmarkUpload> read_benchmark_upload(const std::filesystem::path& text_file,
                                                                   const std::filesystem::path& keys_folder = benchmark_site_keys_folder());
bool write_benchmark_upload(const std::filesystem::path& text_file, const BenchmarkUpload& upload,
                            const std::filesystem::path& keys_folder = benchmark_site_keys_folder());
// After the delete: the link off the text file, the key's file removed.
bool clear_benchmark_upload(const std::filesystem::path& text_file, const std::filesystem::path& keys_folder = benchmark_site_keys_folder());

// The nick as the site keeps it: letters, digits, spaces, "-" and "_" (no
// markdown, no "@", no links), runs of spaces as one, at most 32 characters.
[[nodiscard]] std::string benchmark_site_nick(std::string_view typed);

// gzip (RFC 1952) of `data`.
[[nodiscard]] std::string gzip_bytes(std::string_view data);

// The site's answer to an upload or a delete.
struct BenchmarkSiteAnswer {
    bool ok = false;
    int status = 0;          // HTTP; 0: no answer
    BenchmarkUpload upload;  // an upload's
    // What went wrong: the site's code ("too_large", "invalid",
    // "rate_limited" ...) or the game's own: "network", "no_file",
    // "bad_file" (not a result the game wrote), "bad_answer".
    std::string error;
    std::string detail;      // the site's message (English), the system's
};

// The result's JSON (beside its text file) sent to `site`, with the nick.
[[nodiscard]] BenchmarkSiteAnswer upload_benchmark(const std::string& site, const std::filesystem::path& json_file, std::string_view nick);
// The result deleted from its site with its key (gone already: ok too).
[[nodiscard]] BenchmarkSiteAnswer delete_benchmark_upload(const BenchmarkUpload& upload);
// What went wrong, in plain words in the menu's language.
[[nodiscard]] std::string benchmark_site_error_text(const BenchmarkSiteAnswer& answer, bool deleting);

} // namespace openrts::viewer
