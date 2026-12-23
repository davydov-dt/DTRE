#include <openrts/trainz/tzarc.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openrts::trainz {

namespace {

std::uint32_t be32(const char* data) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(data[0])) << 24 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[1])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[2])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[3]));
}

std::uint64_t be64(const char* data) {
    return static_cast<std::uint64_t>(be32(data)) << 32 | static_cast<std::uint64_t>(be32(data + 4));
}

} // namespace

bool parse_tzarc_directory(const std::string_view prefix, TzarcDirectory& out, bool& complete, std::string& error) {
    out = {};
    complete = false;
    if (prefix.size() < 4) return false;
    if (prefix.substr(0, 4) != "TZac") {
        error = "not a TZarc file (missing TZac header)";
        return false;
    }
    if (prefix.size() < 8) return false;
    const auto version = be32(prefix.data() + 4);
    if (version != 1) {
        error = "unsupported TZarc version " + std::to_string(version);
        return false;
    }
    if (prefix.size() < 12) return false;
    const auto count = be32(prefix.data() + 8);
    if (count > 2'000'000) {
        error = "TZarc directory has an implausible file count";
        return false;
    }
    std::size_t pos = 12;
    std::vector<TzarcEntry> entries;
    entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        if (pos >= prefix.size()) return false;
        const auto name_length = static_cast<std::size_t>(static_cast<unsigned char>(prefix[pos]));
        ++pos;
        if (name_length > 255) {
            error = "TZarc file name is too long";
            return false;
        }
        if (pos + name_length + 8 > prefix.size()) return false;
        TzarcEntry entry;
        entry.name.assign(prefix.substr(pos, name_length));
        pos += name_length;
        entry.size = be64(prefix.data() + pos);
        pos += 8;
        entries.push_back(std::move(entry));
    }
    if (pos + 4 > prefix.size()) return false;
    pos += 4; // trailer / random value
    std::uint64_t offset = pos;
    for (auto& entry : entries) {
        entry.offset = offset;
        if (entry.size > (std::numeric_limits<std::uint64_t>::max)() - offset) {
            error = "TZarc file sizes overflow";
            return false;
        }
        offset += entry.size;
    }
    out.entries = std::move(entries);
    out.data_offset = pos;
    complete = true;
    return true;
}

TzarcFile::TzarcFile(TzarcFile&& other) noexcept
    : path_(std::move(other.path_)), handle_(other.handle_), size_(other.size_), entries_(std::move(other.entries_)) {
    other.handle_ = nullptr;
    other.size_ = 0;
}

TzarcFile& TzarcFile::operator=(TzarcFile&& other) noexcept {
    if (this != &other) {
        close();
        path_ = std::move(other.path_);
        handle_ = other.handle_;
        size_ = other.size_;
        entries_ = std::move(other.entries_);
        other.handle_ = nullptr;
        other.size_ = 0;
    }
    return *this;
}

TzarcFile::~TzarcFile() { close(); }

void TzarcFile::close() {
#ifdef _WIN32
    if (handle_ && handle_ != INVALID_HANDLE_VALUE) CloseHandle(static_cast<HANDLE>(handle_));
#endif
    handle_ = nullptr;
    size_ = 0;
    entries_.clear();
}

bool TzarcFile::open(const std::filesystem::path& path, std::string& error) {
    close();
#ifdef _WIN32
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "cannot open tzarc";
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) {
        CloseHandle(file);
        error = "cannot read tzarc size";
        return false;
    }
    handle_ = file;
    size_ = static_cast<std::uint64_t>(size.QuadPart);
#else
    std::error_code ec;
    size_ = static_cast<std::uint64_t>(std::filesystem::file_size(path, ec));
    if (ec || size_ == 0) {
        error = "cannot read tzarc size";
        return false;
    }
    handle_ = std::fopen(path.string().c_str(), "rb");
    if (!handle_) {
        error = "cannot open tzarc";
        return false;
    }
#endif
    path_ = path;
    // The directory is small; grow a prefix until it parses completely.
    std::uint64_t want = (std::min)(size_, std::uint64_t{65536});
    while (true) {
        std::string prefix;
        if (!read_range(0, want, prefix, error)) {
            close();
            return false;
        }
        TzarcDirectory directory;
        bool complete = false;
        std::string parse_error;
        if (parse_tzarc_directory(prefix, directory, complete, parse_error)) {
            if (directory.data_offset > size_) {
                close();
                error = "TZarc directory runs past the file";
                return false;
            }
            if (!directory.entries.empty() && directory.entries.back().offset + directory.entries.back().size > size_) {
                close();
                error = "TZarc contents run past the file";
                return false;
            }
            entries_ = std::move(directory.entries);
            return true;
        }
        if (!parse_error.empty() || want >= size_) {
            close();
            error = parse_error.empty() ? "TZarc directory is truncated" : parse_error;
            return false;
        }
        want = (std::min)(size_, want * 2);
    }
}

bool TzarcFile::read_range(const std::uint64_t offset, const std::uint64_t size, std::string& out, std::string& error) {
    if (!handle_) {
        error = "tzarc is not open";
        return false;
    }
    if (offset > size_ || size > size_ - offset) {
        error = "tzarc read runs past the end of the archive";
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
#ifdef _WIN32
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(static_cast<HANDLE>(handle_), position, nullptr, FILE_BEGIN)) {
        error = "tzarc seek failed";
        return false;
    }
    std::uint64_t done = 0;
    while (done < size) {
        DWORD got = 0;
        const auto request = static_cast<DWORD>((std::min)(size - done, std::uint64_t{1u << 24}));
        if (!ReadFile(static_cast<HANDLE>(handle_), out.data() + done, request, &got, nullptr) || got == 0) {
            error = "tzarc read failed";
            return false;
        }
        done += got;
    }
#else
    auto* stream = static_cast<std::FILE*>(handle_);
    if (std::fseek(stream, static_cast<long>(offset), SEEK_SET) != 0) {
        error = "tzarc seek failed";
        return false;
    }
    if (std::fread(out.data(), 1, out.size(), stream) != out.size()) {
        error = "tzarc read failed";
        return false;
    }
#endif
    return true;
}

std::optional<std::string> TzarcFile::read_entry(const TzarcEntry& entry, std::string& error) {
    std::string out;
    if (!read_range(entry.offset, entry.size, out, error)) return std::nullopt;
    return out;
}

} // namespace openrts::trainz
