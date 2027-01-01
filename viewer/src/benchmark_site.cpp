// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "benchmark_site.hpp"

#include "benchmark.hpp"
#include "gpu_busy.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/platform/http.hpp>

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <vector>

namespace openrts::viewer {
namespace {

constexpr std::initializer_list<const char*> upload_keys = {"site", "site_id", "site_url", "site_delete_token"};

[[nodiscard]] std::string trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
    return std::string(text);
}

[[nodiscard]] std::optional<std::string> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Through a .tmp beside it, then in its place.
bool write_file(const std::filesystem::path& file, const std::string& text) {
    auto tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        if (!out) return false;
    }
    std::error_code error;
    std::filesystem::rename(tmp, file, error);
    if (error) std::filesystem::remove(tmp, error);
    return !error;
}

// The text file's lines but those of `keys`.
[[nodiscard]] std::optional<std::string> without_keys(const std::filesystem::path& text_file, const std::initializer_list<const char*> keys) {
    const auto text = read_file(text_file);
    if (!text) return std::nullopt;
    std::string out;
    std::istringstream lines(*text);
    for (std::string line; std::getline(lines, line);) {
        const auto eq = line.find('=');
        const auto key = eq == std::string::npos ? std::string{} : trimmed(std::string_view(line).substr(0, eq));
        if (std::any_of(keys.begin(), keys.end(), [&](const char* k) { return key == k; })) continue;
        out += line;
        out += '\n';
    }
    return out;
}

[[nodiscard]] bool id_like(const std::string& id) {
    if (id.size() != 16) return false;
    for (std::size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool dash = i == 4 || i == 7 || i == 10;
        if (dash ? c != '-' : !((c >= '0' && c <= '9') || (i > 10 && c >= 'a' && c <= 'z'))) return false;
    }
    return true;
}

[[nodiscard]] bool token_like(const std::string& token) {
    if (token.size() < 20 || token.size() > 128) return false;
    return std::all_of(token.begin(), token.end(), [](const char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
    });
}

// The site's lines of a result's text file as they are (delete_token: an
// older game's site_delete_token).
[[nodiscard]] BenchmarkUpload upload_lines(const std::string& text) {
    BenchmarkUpload upload;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const auto key = trimmed(std::string_view(line).substr(0, eq));
        const auto value = trimmed(std::string_view(line).substr(eq + 1));
        if (key == "site") upload.site = value;
        else if (key == "site_id") upload.id = value;
        else if (key == "site_url") upload.url = value;
        else if (key == "site_delete_token") upload.delete_token = value;
    }
    return upload;
}

// A result's key file: the site's host and the result's id in its name
// (a test site's ids may be the real one's).
[[nodiscard]] std::filesystem::path key_file(const std::filesystem::path& keys_folder, const std::string& site, const std::string& id) {
    auto host = site.substr(site.find("://") == std::string::npos ? 0 : site.find("://") + 3);
    for (char& c : host)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-')) c = '_';
    return keys_folder / (host + "_" + id + ".key");
}

// The key kept for the result `id` on `site`, when it is there.
[[nodiscard]] std::optional<std::string> read_key(const std::filesystem::path& keys_folder, const std::string& site, const std::string& id) {
    const auto text = read_file(key_file(keys_folder, site, id));
    if (!text) return std::nullopt;
    std::string kept_site, kept_id, token;
    std::istringstream lines(*text);
    for (std::string line; std::getline(lines, line);) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const auto key = trimmed(std::string_view(line).substr(0, eq));
        const auto value = trimmed(std::string_view(line).substr(eq + 1));
        if (key == "site") kept_site = value;
        else if (key == "site_id") kept_id = value;
        else if (key == "site_delete_token") token = value;
    }
    if (kept_site != site || kept_id != id || !token_like(token)) return std::nullopt;
    return token;
}

bool write_key(const std::filesystem::path& keys_folder, const std::string& site, const std::string& id, const std::string& token) {
    std::error_code error;
    std::filesystem::create_directories(keys_folder, error);
    return write_file(key_file(keys_folder, site, id), "site = " + site + "\nsite_id = " + id + "\nsite_delete_token = " + token + "\n");
}

// An address the game may send to: https://, or http:// to this computer.
[[nodiscard]] bool site_like(const std::string& address) {
    if (address.rfind("https://", 0) == 0) return address.size() > 8;
    for (const char* local : {"http://127.0.0.1", "http://localhost", "http://[::1]"})
        if (address.rfind(local, 0) == 0) return true;
    return false;
}

[[nodiscard]] std::string percent_encoded(std::string_view text) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// A letter the nick may have beyond ASCII: Latin's, Greek's, Cyrillic's
// (the site, the judge, keeps every Unicode letter).
[[nodiscard]] bool nick_letter(const char32_t c) {
    if (c >= 0xC0 && c <= 0x24F) return c != 0xD7 && c != 0xF7;
    return (c >= 0x370 && c <= 0x3FF && c != 0x37E && c != 0x387) || (c >= 0x400 && c <= 0x52F && !(c >= 0x482 && c <= 0x489));
}

[[nodiscard]] std::string user_agent() { return "openRTS/" + std::string(core::version()) + " (benchmark upload)"; }

using core::json5::Kind;
using core::json5::Value;

[[nodiscard]] Value number_value(const double v) {
    Value out;
    out.kind = Kind::number;
    out.number = v;
    return out;
}

[[nodiscard]] Value array_value(std::vector<Value> items) {
    Value out;
    out.kind = Kind::array;
    out.items = std::move(items);
    return out;
}

// A time as sent: to a hundredth of a millisecond.
[[nodiscard]] double hundredths(const double ms) { return std::round(ms * 100.0) / 100.0; }

[[nodiscard]] const Value* numbers(const Value& frames, const char* key, const std::size_t n, const bool nulls) {
    const auto* v = frames.find(key);
    if (!v || !v->is_array() || (n != 0 && v->items.size() != n)) return nullptr;
    for (const auto& item : v->items)
        if (!item.is_number() && !(nulls && item.is_null())) return nullptr;
    return v;
}

// A part's frames in bins (benchmark_upload_json), as the site's page draws
// them: the same sums in the same order as the site's own tests do
// (services/bench-site/test/to-upload.mjs).
[[nodiscard]] std::optional<Value> series_of(const Value& frames) {
    if (!frames.is_object()) return std::nullopt;
    const auto* frame_ms = numbers(frames, "frame_ms", 0, false);
    if (!frame_ms || frame_ms->items.empty()) return std::nullopt;
    const std::size_t n = frame_ms->items.size();
    const auto* cpu_ms = numbers(frames, "cpu_ms", n, false);
    const auto* gpu_ms = numbers(frames, "gpu_ms", n, true);
    const auto* loading = numbers(frames, "loading_frames", 0, false);
    if (!cpu_ms || !gpu_ms || !loading) return std::nullopt;

    double total = 0.0;
    for (const auto& item : frame_ms->items) total += item.number;
    const double seconds = total / 1000.0;
    const auto bins_for = [&](const double bin) { return (std::max)(1.0, std::ceil(seconds / bin - 1e-9)); };
    double bin = std::end(benchmark_upload_bin_seconds)[-1];
    for (const double b : benchmark_upload_bin_seconds) {
        if (bins_for(b) <= static_cast<double>(benchmark_upload_most_bins)) {
            bin = b;
            break;
        }
    }
    const auto bins = static_cast<std::size_t>(bins_for(bin));
    std::vector<std::size_t> count(bins, 0), gpu_count(bins, 0), load(bins, 0);
    std::vector<double> lo(bins, std::numeric_limits<double>::infinity()), hi(bins, 0.0), sum(bins, 0.0), cpu(bins, 0.0), gpu(bins, 0.0);
    std::size_t next = 0; // the next loading frame's place in its list
    double t = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double ms = frame_ms->items[i].number;
        // A frame in the bin of its end (the time the game counts it at).
        t += ms / 1000.0;
        const double at = std::floor((t - 1e-9) / bin);
        const auto c = static_cast<std::size_t>((std::min)(static_cast<double>(bins - 1), (std::max)(0.0, at)));
        ++count[c];
        lo[c] = (std::min)(lo[c], ms);
        hi[c] = (std::max)(hi[c], ms);
        sum[c] += ms;
        cpu[c] += cpu_ms->items[i].number;
        if (const auto& g = gpu_ms->items[i]; g.is_number()) {
            gpu[c] += g.number;
            ++gpu_count[c];
        }
        if (next < loading->items.size() && loading->items[next].number == static_cast<double>(i)) {
            ++load[c];
            ++next;
        }
    }
    const auto column = [&](auto&& value) {
        std::vector<Value> out;
        out.reserve(bins);
        for (std::size_t c = 0; c < bins; ++c) out.push_back(value(c));
        return array_value(std::move(out));
    };
    const auto mean_or_null = [&](const std::vector<double>& sums, const std::vector<std::size_t>& counts) {
        return column([&](const std::size_t c) { return counts[c] ? number_value(hundredths(sums[c] / static_cast<double>(counts[c]))) : Value{}; });
    };
    Value series;
    series.kind = Kind::object;
    series.members.emplace_back("bin_s", number_value(bin));
    series.members.emplace_back("frames", column([&](const std::size_t c) { return number_value(static_cast<double>(count[c])); }));
    series.members.emplace_back("min_ms", column([&](const std::size_t c) { return count[c] ? number_value(hundredths(lo[c])) : Value{}; }));
    series.members.emplace_back("max_ms", column([&](const std::size_t c) { return count[c] ? number_value(hundredths(hi[c])) : Value{}; }));
    series.members.emplace_back("mean_ms", mean_or_null(sum, count));
    series.members.emplace_back("cpu_ms", mean_or_null(cpu, count));
    series.members.emplace_back("gpu_ms", mean_or_null(gpu, gpu_count));
    series.members.emplace_back("gpu_frames", column([&](const std::size_t c) { return number_value(static_cast<double>(gpu_count[c])); }));
    series.members.emplace_back("loading", column([&](const std::size_t c) { return number_value(static_cast<double>(load[c])); }));
    return series;
}

// The site's answer: ok when `wanted`, else its error's code and message.
BenchmarkSiteAnswer answer_of(const platform::HttpResponse& response, const int wanted) {
    BenchmarkSiteAnswer answer;
    answer.status = response.status;
    if (response.status == 0) {
        answer.error = "network";
        answer.detail = response.error;
        return answer;
    }
    const auto parsed = core::json5::parse(response.body);
    const core::json5::Value* root = parsed.ok() && parsed.value->is_object() ? &*parsed.value : nullptr;
    const auto text = [&](const char* key) -> std::string {
        const auto* v = root ? root->find(key) : nullptr;
        return v && v->is_string() ? v->string : std::string{};
    };
    if (response.status == wanted && root) {
        answer.ok = true;
        answer.upload.id = text("id");
        answer.upload.url = text("url");
        answer.upload.delete_token = text("delete_token");
        return answer;
    }
    answer.error = text("error");
    answer.detail = text("message");
    if (answer.error.empty()) answer.error = root ? "bad_answer" : "http";
    return answer;
}

} // namespace

std::string benchmark_site_address(const std::string_view given) {
    std::string address(given);
    if (address.empty()) {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, "OPENRTS_BENCH_SITE") == 0 && value) {
            address = value;
            std::free(value);
        }
#else
        if (const char* value = std::getenv("OPENRTS_BENCH_SITE")) address = value;
#endif
    }
    address = trimmed(address);
    while (!address.empty() && address.back() == '/') address.pop_back();
    if (!site_like(address)) address = std::string(benchmark_site_default);
    return address;
}

std::string benchmark_site_host(const std::string_view address) {
    auto host = address;
    if (const auto scheme = host.find("://"); scheme != std::string_view::npos) host.remove_prefix(scheme + 3);
    if (const auto slash = host.find('/'); slash != std::string_view::npos) host = host.substr(0, slash);
    return std::string(host);
}

std::filesystem::path benchmark_site_keys_folder() { return user_data_directory() / "benchmark_site_keys"; }

std::optional<BenchmarkUpload> read_benchmark_upload(const std::filesystem::path& text_file, const std::filesystem::path& keys_folder) {
    const auto text = read_file(text_file);
    if (!text) return std::nullopt;
    auto upload = upload_lines(*text);
    const std::string old_token = std::move(upload.delete_token);
    upload.delete_token.clear();
    if (!site_like(upload.site) || !id_like(upload.id) || upload.url != upload.site + "/r/" + upload.id) return std::nullopt;
    if (auto kept = read_key(keys_folder, upload.site, upload.id)) upload.delete_token = std::move(*kept);
    if (token_like(old_token)) {
        // An older game's file: the key moves out of it, the file loses it
        // once the keys folder has it (else it stays there, still usable).
        if (upload.delete_token.empty() && write_key(keys_folder, upload.site, upload.id, old_token)) upload.delete_token = old_token;
        if (upload.delete_token == old_token) {
            if (const auto rest = without_keys(text_file, {"site_delete_token"})) write_file(text_file, *rest);
        } else if (upload.delete_token.empty()) {
            upload.delete_token = old_token;
        }
    }
    return upload;
}

bool write_benchmark_upload(const std::filesystem::path& text_file, const BenchmarkUpload& upload, const std::filesystem::path& keys_folder) {
    if (!upload.delete_token.empty() && !write_key(keys_folder, upload.site, upload.id, upload.delete_token)) return false;
    auto text = without_keys(text_file, upload_keys);
    if (!text) return false;
    *text += "site = " + upload.site + "\n";
    *text += "site_id = " + upload.id + "\n";
    *text += "site_url = " + upload.url + "\n";
    return write_file(text_file, *text);
}

bool clear_benchmark_upload(const std::filesystem::path& text_file, const std::filesystem::path& keys_folder) {
    if (const auto text = read_file(text_file)) {
        const auto upload = upload_lines(*text);
        if (site_like(upload.site) && id_like(upload.id)) {
            std::error_code error;
            std::filesystem::remove(key_file(keys_folder, upload.site, upload.id), error);
        }
    }
    const auto text = without_keys(text_file, upload_keys);
    return text && write_file(text_file, *text);
}

std::string benchmark_site_nick(const std::string_view typed) {
    // UTF-8 read a code point at a time; a broken sequence dropped.
    std::string out;
    std::size_t kept = 0;
    bool space = false;
    for (std::size_t i = 0; i < typed.size() && kept < benchmark_nick_most;) {
        const auto c = static_cast<unsigned char>(typed[i]);
        const std::size_t length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (length == 0 || i + length > typed.size()) {
            ++i;
            continue;
        }
        char32_t point = length == 1 ? c : length == 2 ? (c & 0x1F) : length == 3 ? (c & 0x0F) : (c & 0x07);
        bool valid = true;
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(typed[i + k]);
            if ((next >> 6) != 2) valid = false;
            point = (point << 6) | (next & 0x3F);
        }
        const std::string_view bytes = typed.substr(i, length);
        i += valid ? length : 1;
        if (!valid) continue;
        if (point == ' ' || point == '\t') {
            space = !out.empty();
            continue;
        }
        const bool ascii_kept = point < 0x80 && (std::isalnum(static_cast<int>(point)) != 0 || point == '-' || point == '_');
        if (!ascii_kept && !(point >= 0x80 && nick_letter(point))) continue;
        if (space && kept + 1 < benchmark_nick_most) {
            out += ' ';
            ++kept;
        }
        space = false;
        out += bytes;
        ++kept;
    }
    return out;
}

std::string gzip_bytes(const std::string_view data) {
    z_stream stream{};
    // 15 + 16: a gzip header and trailer about the deflate stream.
    if (deflateInit2(&stream, 9, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
    std::string out(deflateBound(&stream, static_cast<uLong>(data.size())) + 32, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    const int result = deflate(&stream, Z_FINISH);
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return result == Z_STREAM_END ? out : std::string{};
}

std::optional<std::string> benchmark_upload_json(const std::string_view result_json, std::string* error) {
    const auto say = [&](std::string why) -> std::optional<std::string> {
        if (error) *error = std::move(why);
        return std::nullopt;
    };
    const auto parsed = core::json5::parse(result_json);
    if (!parsed.ok() || !parsed.value->is_object()) return say("not JSON: " + parsed.error);
    const auto& root = *parsed.value;
    const auto* format = root.find("format");
    if (!format || !format->is_string() || format->string != "openrts-bench/2")
        return say("not a result of openrts-bench/2 (" + (format && format->is_string() ? format->string : std::string("no format")) + ")");
    // The A/B run is for finding where the time goes on one computer: the
    // site compares computers by the ordinary and the full benchmark.
    if (const auto* kind = root.find("kind"); kind && kind->is_string() && kind->string == "ab")
        return say("an A/B run is not sent to the site");
    // A run stopped before its end: its parts are not the whole run's.
    if (const auto* stopped = root.find("interrupted"); stopped && stopped->is_boolean() && stopped->boolean)
        return say("a run stopped before its end is not sent to the site");
    // The computer's facts the site has no field for (an integrated card's
    // shared memory, a laptop on battery; testers 2026-12-21): notes on the
    // first part. The route's version stays here (the site compares by the
    // scene).
    std::vector<std::string> computer_notes;
    if (const auto* computer = root.find("computer"); computer && computer->is_object()) {
        if (const auto* integrated = computer->find("integrated"); integrated && integrated->is_boolean() && integrated->boolean) {
            const auto* shared = computer->find("shared_mb");
            char text[160];
            if (shared && shared->is_number() && shared->number > 0.0)
                std::snprintf(text, sizeof text, "An integrated video card: it draws in the computer's memory, up to %.1f GB of it.", shared->number / 1024.0);
            else
                std::snprintf(text, sizeof text, "An integrated video card: it draws in the computer's memory.");
            computer_notes.emplace_back(text);
        }
        if (const auto* power = computer->find("power"); power && power->is_string() && power->string == "battery")
            computer_notes.emplace_back("Measured on battery: Windows may slow a laptop then.");
    }
    Value upload;
    upload.kind = Kind::object;
    for (const auto& [key, value] : root.members) {
        if (key == "route_version") continue;
        // The number alone: the site takes no build's label after it
        // ("0.78.0 (nightly f1a6b90)").
        if (key == "version" && value.is_string()) {
            Value number = value;
            number.string = value.string.substr(0, value.string.find(' '));
            upload.members.emplace_back(key, std::move(number));
            continue;
        }
        if (key == "computer" && value.is_object()) {
            Value computer;
            computer.kind = Kind::object;
            for (const auto& [name, member] : value.members)
                if (name != "integrated" && name != "shared_mb" && name != "power") computer.members.emplace_back(name, member);
            upload.members.emplace_back(key, std::move(computer));
            continue;
        }
        if (key == "format") {
            Value text;
            text.kind = Kind::string;
            text.string = std::string(benchmark_upload_format);
            upload.members.emplace_back(key, std::move(text));
        } else if (key == "segments") {
            if (!value.is_array() || value.items.empty()) return say("no parts");
            Value parts;
            parts.kind = Kind::array;
            for (std::size_t i = 0; i < value.items.size(); ++i) {
                const auto& part = value.items[i];
                if (!part.is_object()) return say("part " + std::to_string(i) + " is not an object");
                Value out;
                out.kind = Kind::object;
                bool binned = false;
                std::uint64_t behind_frames = 0; // the window out of focus (benchmark.hpp: behind_distorts)
                for (const auto& [name, member] : part.members) {
                    // Other programs on the video card (gpu_busy.hpp): their
                    // names stay here; the numbers go as a note when the part
                    // is marked (the site knows no field of its own for them).
                    // The study's fragments (an A/B run's, not sent): left out.
                    if (name == "fragments") continue;
                    if (name == "foreign_gpu") {
                        if (!member.is_object()) continue;
                        const auto real = [&](const char* key) {
                            const auto* v = member.find(key);
                            return v && v->is_number() ? v->number : 0.0;
                        };
                        ForeignGpuLoad load;
                        load.measured = true;
                        load.threshold = real("threshold");
                        load.seconds = real("seconds");
                        load.mean = real("mean");
                        load.most = real("max");
                        load.seconds_over = real("seconds_over");
                        load.samples = static_cast<int>(real("samples"));
                        if (!foreign_load_distorts(load)) continue;
                        for (auto& [field, notes] : out.members) {
                            if (field != "notes" || !notes.is_array() || notes.items.size() >= 8) continue;
                            Value note;
                            note.kind = Kind::string;
                            note.string = foreign_load_numbers_note(load);
                            notes.items.push_back(std::move(note));
                        }
                        continue;
                    }
                    // The pause with the window out of focus (BenchmarkRecorder):
                    // no field on the site; a note when a second or more.
                    if (name == "summary" && member.is_object() && member.find("paused_s")) {
                        Value summary;
                        summary.kind = Kind::object;
                        for (const auto& [field, number] : member.members)
                            if (field != "paused_s") summary.members.emplace_back(field, number);
                        out.members.emplace_back(name, std::move(summary));
                        continue;
                    }
                    if (name != "frames") {
                        out.members.emplace_back(name, member);
                        continue;
                    }
                    if (const auto* behind = member.find("behind_frames"); behind && behind->is_array()) behind_frames = behind->items.size();
                    auto series = series_of(member);
                    if (!series) return say("part " + std::to_string(i) + ": its frames could not be read");
                    out.members.emplace_back("series", std::move(*series));
                    binned = true;
                }
                if (!binned) return say("part " + std::to_string(i) + " has no frames");
                // Measured out of focus too long (benchmark.hpp: focus_unfit): not
                // sent. The notes the site has no field for: the computer's on
                // the first part, a pause's on its part; at most 8 a part.
                std::vector<std::string> extra = parts.items.empty() ? computer_notes : std::vector<std::string>{};
                if (const auto* summary = part.find("summary"); summary && summary->is_object()) {
                    const auto real = [&](const char* key) {
                        const auto* v = summary->find(key);
                        return v && v->is_number() ? v->number : 0.0;
                    };
                    BenchmarkResult focus;
                    focus.paused_seconds = real("paused_s");
                    focus.background_seconds = real("background_s");
                    focus.frames.seconds = real("seconds");
                    if (focus_unfit(focus))
                        return say("the window was out of focus for more than a tenth of the measure: measure again without switching windows");
                    if (focus.paused_seconds >= 1.0) {
                        char text[160];
                        std::snprintf(text, sizeof text, "The measure paused for %.0f s while the window was out of focus.", focus.paused_seconds);
                        extra.emplace_back(text);
                    }
                }
                for (auto& [field, notes] : out.members) {
                    if (field != "notes" || !notes.is_array()) continue;
                    for (const auto& text : extra) {
                        if (notes.items.size() >= 8) break;
                        Value note;
                        note.kind = Kind::string;
                        note.string = text;
                        notes.items.push_back(std::move(note));
                    }
                }
                // The window out of focus: its numbers as a note (the site's
                // summary has its seconds as background_s; no field of its own
                // for the frames).
                if (const auto* summary = out.find("summary"); summary && summary->is_object()) {
                    const auto real = [&](const char* key) {
                        const auto* v = summary->find(key);
                        return v && v->is_number() ? v->number : 0.0;
                    };
                    BenchmarkResult focus;
                    focus.background_seconds = real("background_s");
                    focus.frames.seconds = real("seconds");
                    focus.behind_frames = behind_frames;
                    if (behind_distorts(focus)) {
                        for (auto& [field, notes] : out.members) {
                            if (field != "notes" || !notes.is_array() || notes.items.size() >= 8) continue;
                            Value note;
                            note.kind = Kind::string;
                            note.string = behind_numbers_note(focus);
                            notes.items.push_back(std::move(note));
                        }
                    }
                }
                parts.items.push_back(std::move(out));
            }
            upload.members.emplace_back(key, std::move(parts));
        } else {
            upload.members.emplace_back(key, value);
        }
    }
    return core::json5::write(upload, {.strict = true});
}

BenchmarkSiteAnswer upload_benchmark(const std::string& site, const std::filesystem::path& json_file, const std::string_view nick) {
    BenchmarkSiteAnswer answer;
    const auto file = read_file(json_file);
    if (!file || file->empty()) {
        answer.error = "no_file";
        return answer;
    }
    const auto json = benchmark_upload_json(*file, &answer.detail);
    if (!json) {
        answer.error = "bad_file";
        return answer;
    }
    if (json->size() > benchmark_site_most_bytes) {
        answer.error = "too_large";
        return answer;
    }
    const auto packed = gzip_bytes(*json);
    if (packed.empty()) {
        answer.error = "no_file";
        return answer;
    }
    const auto clean = benchmark_site_nick(nick);
    platform::HttpSend request;
    request.method = "POST";
    request.url = site + "/api/results" + (clean.empty() ? std::string{} : "?nick=" + percent_encoded(clean));
    request.user_agent = user_agent();
    request.headers = {{"Content-Type", "application/json"}, {"Content-Encoding", "gzip"}, {"Accept", "application/json"}};
    request.body = packed;
    request.most = 64u << 10;
    answer = answer_of(platform::http_send(request), 201);
    if (answer.ok) {
        answer.upload.site = site;
        // What the site gave back, checked before it is kept or opened.
        if (!id_like(answer.upload.id) || answer.upload.url != site + "/r/" + answer.upload.id || !token_like(answer.upload.delete_token)) {
            answer.ok = false;
            answer.error = "bad_answer";
        }
    }
    return answer;
}

BenchmarkSiteAnswer delete_benchmark_upload(const BenchmarkUpload& upload) {
    platform::HttpSend request;
    request.method = "DELETE";
    request.url = upload.site + "/api/results/" + upload.id;
    request.user_agent = user_agent();
    request.headers = {{"Authorization", "Bearer " + upload.delete_token}, {"Accept", "application/json"}};
    request.most = 64u << 10;
    auto answer = answer_of(platform::http_send(request), 200);
    // Gone already (deleted before, by hand on the site): the same end.
    if (!answer.ok && answer.status == 404) {
        answer.ok = true;
        answer.error.clear();
    }
    answer.upload = upload;
    return answer;
}

std::string benchmark_site_error_text(const BenchmarkSiteAnswer& answer, const bool deleting) {
    const auto& e = answer.error;
    std::string why;
    if (e == "network") {
        why = trf("No connection with the site: %s", answer.detail.c_str());
    } else if (e == "no_file") {
        why = tr("The result's JSON file is not there: there is nothing to send.");
    } else if (e == "bad_file") {
        why = tr("The result's JSON file could not be read: it is damaged or from another version.");
    } else if (e == "too_large") {
        why = tr("The result is larger than the site takes (more than 256 KB).");
    } else if (e == "rate_limited") {
        why = deleting ? tr("Too many deletes in a row: wait a minute and try again.") : tr("Too many sendings in a row: wait a minute and try again.");
    } else if (e == "busy") {
        why = tr("The site takes no more results this hour: try again later.");
    } else if (e == "bad_token" || e == "no_token") {
        why = tr("The site did not take the delete key.");
    } else if (e == "invalid" || e == "bad_json" || e == "bad_gzip" || e == "unsupported_format" || e == "unsupported_media_type") {
        why = trf("The site did not take the result's file: %s", answer.detail.c_str());
    } else if (e == "bad_answer") {
        why = tr("The site's answer could not be read.");
    } else if (answer.detail.empty()) {
        // Not the site's own answer (Cloudflare's page: the Worker stopped).
        why = trf("The site answered with error %d: try again later.", answer.status);
    } else {
        why = trf("The site answered with error %d: %s", answer.status, answer.detail.c_str());
    }
    return deleting ? trf("Not deleted: %s", why.c_str()) : trf("Not sent: %s", why.c_str());
}

} // namespace openrts::viewer
