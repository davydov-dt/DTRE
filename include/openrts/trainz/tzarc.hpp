#pragma once

// Reader for the uncompressed TZarc v1 container used by a Trainz
// installation's resources/builtin/*.tzarc archives: "TZac", version, a file
// count, length-prefixed names with big-endian 64-bit sizes, a 4-byte
// trailer and then the file contents in directory order. Every asset archive
// inside ("content/kuid ...tzarc") is itself a TZarc v1 archive holding
// config.chump plus the asset's files.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::trainz {

struct TzarcEntry {
    std::string name;
    std::uint64_t offset = 0; // absolute offset of the file contents in the archive
    std::uint64_t size = 0;
};

struct TzarcDirectory {
    std::vector<TzarcEntry> entries;
    std::uint64_t data_offset = 0;
};

// Parse a TZarc v1 directory from an in-memory prefix. `complete` is false
// when the prefix ends before the directory does; on a malformed header it
// stays false and `error` is set.
[[nodiscard]] bool parse_tzarc_directory(std::string_view prefix, TzarcDirectory& out, bool& complete,
                                         std::string& error);

class TzarcFile {
public:
    TzarcFile() = default;
    TzarcFile(const TzarcFile&) = delete;
    TzarcFile& operator=(const TzarcFile&) = delete;
    TzarcFile(TzarcFile&& other) noexcept;
    TzarcFile& operator=(TzarcFile&& other) noexcept;
    ~TzarcFile();

    bool open(const std::filesystem::path& path, std::string& error);
    [[nodiscard]] const std::vector<TzarcEntry>& entries() const noexcept { return entries_; }
    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    bool read_range(std::uint64_t offset, std::uint64_t size, std::string& out, std::string& error);
    std::optional<std::string> read_entry(const TzarcEntry& entry, std::string& error);

private:
    void close();
    std::filesystem::path path_;
    void* handle_ = nullptr;
    std::uint64_t size_ = 0;
    std::vector<TzarcEntry> entries_;
};

} // namespace openrts::trainz
