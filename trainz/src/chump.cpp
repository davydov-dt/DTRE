#include <openrts/trainz/chump.hpp>

#include <openrts/trainz/lzss.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>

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

std::uint32_t read_u32(const std::string_view data, const std::size_t offset) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 1])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 2])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 3])) << 24;
}

std::string tag_name_from(const std::string_view data, const std::size_t offset, const std::uint8_t name_size) {
    std::string name;
    if (name_size > 1) {
        const std::size_t count = (std::min)(static_cast<std::size_t>(name_size - 1), data.size() - (offset + 1));
        name.assign(data.substr(offset + 1, count));
        const auto nul = name.find('\0');
        if (nul != std::string::npos) name.resize(nul);
    }
    return name;
}

struct TagHeader {
    std::string name;
    TagType type = TagType::null;
    std::size_t offset = 0;       // beginning of the length word
    std::size_t value_offset = 0; // after the type byte
    std::size_t end = 0;          // past the value
};

bool read_tag_header(const std::string_view data, const std::size_t pos, const std::size_t limit, TagHeader& out, std::string& error) {
    if (pos + 6 > limit) {
        error = "tag header runs past the container";
        return false;
    }
    const std::uint32_t length = read_u32(data, pos);
    if (length < 3 || pos + 4 + length > limit) {
        error = "tag length runs past the container";
        return false;
    }
    const auto name_size = static_cast<std::uint8_t>(data[pos + 4]);
    if (name_size == 0 || static_cast<std::size_t>(name_size) + 2 > length) {
        error = "tag name length does not fit its length";
        return false;
    }
    const std::size_t type_at = pos + 5 + name_size;
    if (type_at >= pos + 4 + length) {
        error = "tag has no type byte";
        return false;
    }
    out.name = tag_name_from(data, pos + 4, name_size);
    out.type = static_cast<TagType>(static_cast<unsigned char>(data[type_at]));
    out.offset = pos;
    out.value_offset = type_at + 1;
    out.end = pos + 4 + length;
    return true;
}

bool read_metadata_tag(const std::string_view data, const std::size_t begin, const std::size_t end, ChumpAsset& asset, bool& has_kuid,
                       bool& has_compression, std::string& error) {
    std::size_t pos = begin;
    while (pos < end) {
        TagHeader h;
        if (!read_tag_header(data, pos, end, h, error)) return false;
        const auto type = static_cast<std::uint8_t>(h.type);
        if (type == 0x01 && h.name == "trainz-build") {
            // ignore
        } else if (type == 0x01 && h.name == "kuid") {
            // legacy int kuid: user -1
        } else if (type == 0x02 && h.name == "trainz-build") {
            // ignore
        } else if (type == 0x03) {
            std::string value;
            if (h.value_offset < h.end) {
                const auto count = h.end - h.value_offset;
                value.assign(data.substr(h.value_offset, count));
                const auto nul = value.find('\0');
                if (nul != std::string::npos) value.resize(nul);
            }
            if (h.name == "kind") asset.kind = value;
            else if (h.name == "username") asset.username = value;
            else if (h.name == "username-ru") asset.username_ru = value;
            else if (h.name == "compression") asset.compression = value;
            else if (h.name == "kuid") {
                if (auto parsed = parse_kuid(value)) {
                    asset.kuid = *parsed;
                    has_kuid = true;
                }
            }
        } else if (type == 0x0d && h.name == "kuid") {
            if (h.end - h.value_offset >= 8) {
                asset.kuid = kuid_from_packed(read_u32(data, h.value_offset), read_u32(data, h.value_offset + 4));
                has_kuid = true;
            }
        } else if (type == 0x01 && h.name == "kuid") {
            if (h.end - h.value_offset >= 4) {
                const auto raw = read_u32(data, h.value_offset);
                Kuid k;
                k.user = -1;
                k.content = static_cast<std::int32_t>(raw);
                asset.kuid = k;
                has_kuid = true;
            }
        }
        if (h.name == "compression" && type == 0x03) has_compression = true;
        pos = h.end;
    }
    return true;
}

bool parse_tag(const std::string_view data, const std::size_t begin, const std::size_t end, std::vector<ChumpTag>& out, std::string& error,
               const int depth);

bool parse_tag_value(const std::string_view data, const TagHeader& h, ChumpTag& tag, std::string& error, const int depth) {
    tag.type = h.type;
    tag.value_offset = h.value_offset;
    tag.end = h.end;
    switch (static_cast<std::uint8_t>(h.type)) {
    case 0x00:
        if (depth > 48) {
            error = "tags nested too deeply";
            return false;
        }
        if (!parse_tag(data, h.value_offset, h.end, tag.children, error, depth + 1)) return false;
        break;
    case 0x01:
        if (h.end >= h.value_offset + 4) tag.integer = static_cast<std::int32_t>(read_u32(data, h.value_offset));
        break;
    case 0x02:
        if (h.end >= h.value_offset + 4) {
            const auto bits = read_u32(data, h.value_offset);
            float number = 0.0f;
            std::memcpy(&number, &bits, sizeof number);
            tag.number = number;
        }
        break;
    case 0x03: {
        if (h.value_offset < h.end) {
            tag.text.assign(data.substr(h.value_offset, h.end - h.value_offset));
            const auto nul = tag.text.find('\0');
            if (nul != std::string::npos) tag.text.resize(nul);
        }
        break;
    }
    case 0x04:
    case 0x05:
        break;
    case 0x0d:
        if (h.end >= h.value_offset + 8) tag.kuid = kuid_from_packed(read_u32(data, h.value_offset), read_u32(data, h.value_offset + 4));
        break;
    default:
        error = "unknown tag type " + std::to_string(static_cast<int>(static_cast<std::uint8_t>(h.type))) + " at offset " + std::to_string(h.offset);
        return false;
    }
    return true;
}

bool parse_tag(const std::string_view data, const std::size_t begin, const std::size_t end, std::vector<ChumpTag>& out, std::string& error,
               const int depth) {
    std::size_t pos = begin;
    while (pos < end) {
        TagHeader h;
        if (!read_tag_header(data, pos, end, h, error)) return false;
        ChumpTag tag;
        tag.name = std::move(h.name);
        if (!parse_tag_value(data, h, tag, error, depth)) return false;
        out.push_back(std::move(tag));
        pos = h.end;
    }
    return true;
}

void collect_files(const ChumpTag& container, const std::string& prefix, std::vector<ChumpFile::FileRef>& out) {
    for (const auto& child : container.children) {
        if (child.type == TagType::container) {
            collect_files(child, prefix + child.name + "/", out);
        } else if (child.type == TagType::binary) {
            out.push_back({prefix + child.name, child.value_offset, child.size()});
        }
    }
}

} // namespace

const ChumpTag* ChumpTag::find(const std::string_view tag_name) const {
    for (const auto& child : children)
        if (child.name == tag_name) return &child;
    return nullptr;
}

std::vector<const ChumpTag*> ChumpTag::find_all(const std::string_view tag_name) const {
    std::vector<const ChumpTag*> found;
    for (const auto& child : children)
        if (child.name == tag_name) found.push_back(&child);
    return found;
}

ChumpFile::ChumpFile(ChumpFile&& other) noexcept
    : data_owned_(std::move(other.data_owned_)), mapped_(other.mapped_), file_handle_(other.file_handle_),
      mapping_handle_(other.mapping_handle_), data_(other.data_), assets_(std::move(other.assets_)) {
    other.mapped_ = nullptr;
    other.file_handle_ = nullptr;
    other.mapping_handle_ = nullptr;
    other.data_ = {};
    other.assets_.clear();
    if (!data_owned_.empty()) data_ = data_owned_;
}

ChumpFile& ChumpFile::operator=(ChumpFile&& other) noexcept {
    if (this != &other) {
        close();
        data_owned_ = std::move(other.data_owned_);
        mapped_ = other.mapped_;
        file_handle_ = other.file_handle_;
        mapping_handle_ = other.mapping_handle_;
        data_ = other.data_;
        assets_ = std::move(other.assets_);
        other.mapped_ = nullptr;
        other.file_handle_ = nullptr;
        other.mapping_handle_ = nullptr;
        other.data_ = {};
        other.assets_.clear();
        if (!data_owned_.empty()) data_ = data_owned_;
        else if (mapped_ != nullptr) {
            // data_ already points into the moved mapping.
        }
    }
    return *this;
}

ChumpFile::~ChumpFile() { close(); }

void ChumpFile::close() {
#ifdef _WIN32
    if (mapped_) UnmapViewOfFile(mapped_);
    if (mapping_handle_) CloseHandle(static_cast<HANDLE>(mapping_handle_));
    if (file_handle_ && file_handle_ != INVALID_HANDLE_VALUE) CloseHandle(static_cast<HANDLE>(file_handle_));
    mapped_ = nullptr;
    mapping_handle_ = nullptr;
    file_handle_ = nullptr;
#endif
    data_ = {};
    data_owned_.clear();
    assets_.clear();
}

bool ChumpFile::open(const std::filesystem::path& path, std::string& error) {
    close();
#ifdef _WIN32
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "cannot open file";
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > (1LL << 40)) {
        CloseHandle(file);
        error = "cannot read file size";
        return false;
    }
    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
        CloseHandle(file);
        error = "cannot map file";
        return false;
    }
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(mapping);
        CloseHandle(file);
        error = "cannot map file view";
        return false;
    }
    file_handle_ = file;
    mapping_handle_ = mapping;
    mapped_ = static_cast<const char*>(view);
    data_ = std::string_view(mapped_, static_cast<std::size_t>(size.QuadPart));
#else
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open file";
        return false;
    }
    data_owned_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    data_ = data_owned_;
#endif
    if (data_.size() < 16 || std::string_view(data_.data(), 4) != "ACS$") {
        close();
        error = "not a CDP file (missing ACS$ header)";
        return false;
    }
    const std::uint32_t content_length = read_u32(data_, 12);
    std::size_t top_end = 16 + static_cast<std::size_t>(content_length);
    if (top_end > data_.size() || top_end < 16) top_end = data_.size();

    std::size_t pos = 16;
    while (pos < top_end) {
        TagHeader h;
        if (!read_tag_header(data_, pos, top_end, h, error)) {
            close();
            error = "CDP top level: " + error;
            return false;
        }
        if (h.name == "assets" && h.type == TagType::container) {
            std::size_t child = h.value_offset;
            while (child < h.end) {
                TagHeader asset_header;
                if (!read_tag_header(data_, child, h.end, asset_header, error)) {
                    close();
                    error = "CDP assets: " + error;
                    return false;
                }
                if (asset_header.type != TagType::container) {
                    child = asset_header.end;
                    continue;
                }
                ChumpAsset asset;
                asset.container_name = asset_header.name;
                asset.body_begin = asset_header.value_offset;
                asset.body_end = asset_header.end;
                bool has_kuid = false;
                bool has_compression = false;
                if (!read_metadata_tag(data_, asset.body_begin, asset.body_end, asset, has_kuid, has_compression, error)) {
                    close();
                    error = "CDP asset " + asset.container_name + ": " + error;
                    return false;
                }
                if (!has_kuid) {
                    if (auto parsed = parse_kuid(asset.container_name)) asset.kuid = *parsed;
                }
                assets_.push_back(std::move(asset));
                child = asset_header.end;
            }
        }
        pos = h.end;
    }
    return true;
}

std::vector<ChumpTag> ChumpFile::parse_tags(const std::size_t begin, const std::size_t end, std::string& error) const {
    std::vector<ChumpTag> tags;
    parse_tag(data_, begin, (std::min)(end, data_.size()), tags, error, 0);
    return tags;
}

std::vector<ChumpTag> ChumpFile::asset_tags(const std::size_t index, std::string& error) const {
    if (index >= assets_.size()) {
        error = "asset index out of range";
        return {};
    }
    return parse_tags(assets_[index].body_begin, assets_[index].body_end, error);
}

bool ChumpFile::is_compressed(const std::vector<ChumpTag>& tags) const {
    for (const auto& tag : tags) {
        if (tag.name == "compression" && tag.type == TagType::string) {
            std::string value = tag.text;
            for (auto& c : value) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return value == "LZSS";
        }
    }
    return false;
}

std::vector<ChumpFile::FileRef> ChumpFile::files(const std::vector<ChumpTag>& tags) const {
    std::vector<FileRef> out;
    for (const auto& tag : tags) {
        if (tag.name == "files" && tag.type == TagType::container) collect_files(tag, "", out);
    }
    return out;
}

std::optional<std::string> ChumpFile::read_file(const FileRef& file, const bool lzss, std::string& error) const {
    if (file.offset > data_.size() || file.size > data_.size() - file.offset) {
        error = "file bytes past the end of the CDP";
        return std::nullopt;
    }
    const std::string_view raw = data_.substr(file.offset, file.size);
    if (!lzss) return std::string(raw);
    return decode_blob(raw, error);
}

std::string_view ChumpFile::raw_file(const FileRef& file) const {
    if (file.offset > data_.size() || file.size > data_.size() - file.offset) return {};
    return data_.substr(file.offset, file.size);
}

const ChumpTag* ChumpFile::find_tag(const std::vector<ChumpTag>& tags, const std::string_view name) {
    for (const auto& tag : tags)
        if (tag.name == name) return &tag;
    return nullptr;
}

bool parse_chump_config(const std::string_view bytes, ChumpConfig& out, std::string& error) {
    out = {};
    if (bytes.size() < 16 || std::string_view(bytes.data(), 4) != "ACS$") {
        error = "not a chump config (missing ACS$ header)";
        return false;
    }
    const std::uint32_t content_length = read_u32(bytes, 12);
    std::size_t top_end = 16 + static_cast<std::size_t>(content_length);
    if (top_end > bytes.size() || top_end < 16) {
        error = "chump config length runs past the file";
        return false;
    }
    bool has_kuid = false;
    bool has_compression = false;
    if (!read_metadata_tag(bytes, 16, top_end, out.info, has_kuid, has_compression, error)) return false;
    if (!parse_tag(bytes, 16, top_end, out.tags, error, 0)) return false;
    return true;
}

std::string tag_text(const ChumpTag& tag) {
    switch (tag.type) {
    case TagType::container: return std::to_string(tag.children.size()) + " children";
    case TagType::int32: return std::to_string(tag.integer);
    case TagType::float32: return std::to_string(tag.number);
    case TagType::string: return tag.text;
    case TagType::kuid: return kuid_text(tag.kuid);
    case TagType::binary: return "binary " + std::to_string(tag.size());
    case TagType::null: return "";
    }
    return {};
}

} // namespace openrts::trainz
