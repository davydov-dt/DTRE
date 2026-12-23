#pragma once

// The Trainz CHUMP container (.cdp): "ACS$", u32 version, u32 reserved,
// u32 content length, then a tree of tags. A CDP pack holds its assets in
// the top-level "assets" container, each named after its KUID and carrying
// its config tags and a "files" container of folders and LZSS file blobs.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/trainz/kuid.hpp>

namespace openrts::trainz {

enum class TagType : std::uint8_t {
    container = 0x00,
    int32 = 0x01,
    float32 = 0x02,
    string = 0x03,
    binary = 0x04,
    null = 0x05,
    kuid = 0x0d,
};

struct ChumpTag {
    std::string name;
    TagType type = TagType::null;
    std::size_t value_offset = 0;
    std::size_t end = 0;
    std::int64_t integer = 0;
    double number = 0.0;
    std::string text;
    Kuid kuid;
    std::vector<ChumpTag> children;

    [[nodiscard]] const ChumpTag* find(std::string_view tag_name) const;
    [[nodiscard]] std::vector<const ChumpTag*> find_all(std::string_view tag_name) const;
    [[nodiscard]] bool container() const noexcept { return type == TagType::container; }
    [[nodiscard]] bool binary() const noexcept { return type == TagType::binary; }
    [[nodiscard]] std::size_t size() const noexcept { return end >= value_offset ? end - value_offset : 0; }
};

struct ChumpAsset {
    std::string container_name;
    Kuid kuid;
    std::string kind;
    std::string username;
    std::string username_ru;
    std::string compression;
    std::size_t body_begin = 0; // the asset's own tags
    std::size_t body_end = 0;
};

class ChumpFile {
public:
    ChumpFile() = default;
    ChumpFile(const ChumpFile&) = delete;
    ChumpFile& operator=(const ChumpFile&) = delete;
    ChumpFile(ChumpFile&& other) noexcept;
    ChumpFile& operator=(ChumpFile&& other) noexcept;
    ~ChumpFile();

    bool open(const std::filesystem::path& path, std::string& error);
    [[nodiscard]] const std::vector<ChumpAsset>& assets() const noexcept { return assets_; }
    [[nodiscard]] std::string_view data() const noexcept { return data_; }
    [[nodiscard]] bool is_open() const noexcept { return !data_.empty(); }

    std::vector<ChumpTag> asset_tags(std::size_t index, std::string& error) const;
    std::vector<ChumpTag> parse_tags(std::size_t begin, std::size_t end, std::string& error) const;
    [[nodiscard]] bool is_compressed(const std::vector<ChumpTag>& tags) const;

    struct FileRef {
        std::string path; // with '/' separators
        std::size_t offset = 0;
        std::size_t size = 0;
    };
    [[nodiscard]] std::vector<FileRef> files(const std::vector<ChumpTag>& tags) const;
    [[nodiscard]] std::optional<std::string> read_file(const FileRef& file, bool lzss, std::string& error) const;
    [[nodiscard]] std::string_view raw_file(const FileRef& file) const;

    // The tag with `name` at the top level of `tags` or null.
    [[nodiscard]] static const ChumpTag* find_tag(const std::vector<ChumpTag>& tags, std::string_view name);

private:
    void close();
    std::string data_owned_;
    const char* mapped_ = nullptr;
    void* file_handle_ = nullptr;
    void* mapping_handle_ = nullptr;
    std::string_view data_;
    std::vector<ChumpAsset> assets_;
};

struct ChumpConfig {
    ChumpAsset info;
    std::vector<ChumpTag> tags;
};

// A standalone config.chump (`ACS$` header followed by the asset's tags, as
// stored inside TZarc asset archives).
[[nodiscard]] bool parse_chump_config(std::string_view bytes, ChumpConfig& out, std::string& error);

// A generic tag value as text: strings as they are, ints/floats printed,
// KUIDs as text, containers as their child count (for metadata printing).
[[nodiscard]] std::string tag_text(const ChumpTag& tag);

} // namespace openrts::trainz
