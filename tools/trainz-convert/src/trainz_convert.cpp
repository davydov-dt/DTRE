#include <openrts/trainz_convert/trainz_convert.hpp>

#include <openrts/trainz/chump.hpp>
#include <openrts/trainz/gltf.hpp>
#include <openrts/trainz/gnd.hpp>
#include <openrts/trainz/im.hpp>
#include <openrts/trainz/mapfiles.hpp>
#include <openrts/trainz/obs.hpp>
#include <openrts/trainz/srt.hpp>
#include <openrts/trainz/texture.hpp>
#include <openrts/trainz/trackfile.hpp>
#include <openrts/trainz/trainzmesh.hpp>
#include <openrts/trainz/tzarc.hpp>

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openrts::trainz_convert {

namespace fs = std::filesystem;
using trainz::ChumpAsset;
using trainz::ChumpFile;
using trainz::ChumpTag;
using FileRef = ChumpFile::FileRef;
using trainz::GndBoard;
using trainz::Kuid;
using trainz::TzarcDirectory;
using trainz::TzarcFile;

namespace {

constexpr double board_size = 720.0;
constexpr double tile_size = 2048.0;
constexpr int board_stride = 76;

std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

bool write_bytes(const fs::path& file, const std::string_view bytes) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

std::string sanitize_kuid(const Kuid& kuid) {
    auto fix = [](std::string text) {
        for (auto& c : text) {
            if (c == '-') c = 'm';
            else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c = '_';
        }
        return text;
    };
    return "kuid_" + fix(std::to_string(kuid.user)) + "_" + fix(std::to_string(kuid.content)) + "_" + std::to_string(kuid.version);
}

std::string sanitize_name(std::string_view text) {
    std::string out;
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')
            out.push_back(raw);
        else if (c == ' ' || c == ':' || c == '/' || c == '\\')
            out.push_back('_');
    }
    if (out.empty()) out = "route";
    return out;
}

std::string normalize_rel(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t start = 0;
    while (start < text.size() && (text[start] == '/' || text[start] == '\\')) ++start;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char c = text[i] == '\\' ? '/' : text[i];
        if (c == '/' && !out.empty() && out.back() == '/') continue;
        out.push_back(c);
    }
    return out;
}

std::string basename_of(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

bool ends_with_ci(const std::string_view text, const std::string_view suffix) {
    return text.size() >= suffix.size() && lower(text.substr(text.size() - suffix.size())) == lower(suffix);
}

std::string strip_ext(const std::string& name) {
    const auto dot = name.find_last_of('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

std::string extension_of(const std::string& name) {
    const auto dot = name.find_last_of('.');
    return dot == std::string::npos ? std::string{} : lower(name.substr(dot));
}

const std::array<const char*, 7> image_extensions = {".tga", ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp"};

bool is_image_extension(const std::string& ext) {
    return std::find(image_extensions.begin(), image_extensions.end(), lower(ext)) != image_extensions.end();
}

struct AssetView {
    std::size_t cdp = 0;
    std::size_t index = 0;
    ChumpAsset info;
    bool compressed = false;
    std::shared_ptr<std::string> memory; // TZarc asset bytes (file offsets are relative to it)
    std::vector<ChumpTag> tags;
    std::vector<FileRef> files;
    std::unordered_map<std::string, std::size_t> path_index;
    std::unordered_map<std::string, std::vector<std::size_t>> name_index;

    const FileRef* find(std::string_view path) const {
        const auto rel = lower(normalize_rel(path));
        auto it = path_index.find(rel);
        if (it != path_index.end()) return &files[it->second];
        const auto base = lower(basename_of(rel));
        auto named = name_index.find(base);
        if (named != name_index.end() && !named->second.empty()) return &files[named->second.front()];
        return nullptr;
    }
    const FileRef* find_exact(std::string_view path) const {
        const auto rel = lower(normalize_rel(path));
        auto it = path_index.find(rel);
        return it == path_index.end() ? nullptr : &files[it->second];
    }
};

class AssetLibrary {
public:
    bool add_cdp(const fs::path& path, std::string& error) {
        auto file = std::make_unique<ChumpFile>();
        if (!file->open(path, error)) return false;
        const auto cdp_index = cdps_.size();
        Cdp entry;
        entry.path = path;
        entry.file = std::move(file);
        for (std::size_t i = 0; i < entry.file->assets().size(); ++i) {
            const auto& asset = entry.file->assets()[i];
            by_key_[trainz::kuid_key(asset.kuid)].push_back({cdp_index, i, false, asset.kuid});
        }
        cdps_.push_back(std::move(entry));
        return true;
    }

    // A Trainz built-in content archive: each "content/…tzarc" entry is one
    // asset archive holding config.chump and the asset's files.
    bool add_tzarc(const fs::path& path, std::string& error) {
        auto file = std::make_unique<TzarcFile>();
        if (!file->open(path, error)) return false;
        const auto archive_index = tzarcs_.size();
        std::size_t added = 0;
        for (const auto& entry : file->entries()) {
            if (!ends_with_ci(entry.name, ".tzarc")) continue;
            TzarcDirectory directory;
            if (!read_inner_directory(*file, entry, directory, error)) continue;
            const trainz::TzarcEntry* config = nullptr;
            for (const auto& inner : directory.entries) {
                if (lower(basename_of(inner.name)) == "config.chump") {
                    config = &inner;
                    break;
                }
            }
            if (!config) continue;
            std::string config_bytes;
            std::string config_error;
            if (!file->read_range(entry.offset + config->offset, config->size, config_bytes, config_error)) continue;
            trainz::ChumpConfig parsed;
            if (!trainz::parse_chump_config(config_bytes, parsed, config_error)) continue;
            const auto asset_index = tzarc_assets_.size();
            tzarc_assets_.push_back({archive_index, entry, std::move(parsed.info)});
            by_key_[trainz::kuid_key(tzarc_assets_.back().info.kuid)].push_back({0, asset_index, true, tzarc_assets_.back().info.kuid});
            ++added;
        }
        tzarcs_.push_back({path, std::move(file)});
        (void)added;
        return true;
    }

    [[nodiscard]] std::size_t cdp_count() const noexcept { return cdps_.size(); }
    [[nodiscard]] const ChumpFile& cdp(const std::size_t index) const { return *cdps_[index].file; }

    [[nodiscard]] std::size_t asset_count() const {
        std::size_t count = tzarc_assets_.size();
        for (const auto& cdp : cdps_) count += cdp.file->assets().size();
        return count;
    }

    struct Location {
        std::size_t cdp = 0;
        std::size_t index = 0;
        bool tzarc = false;
    };

    [[nodiscard]] std::optional<Location> locate(const Kuid& kuid, std::string_view prefer_kind = {}) const {
        auto it = by_key_.find(trainz::kuid_key(kuid));
        if (it == by_key_.end() || it->second.empty()) return std::nullopt;
        std::optional<Location> best;
        int best_score = -1;
        for (const auto& candidate : it->second) {
            const auto& info = candidate.tzarc ? tzarc_assets_[candidate.index].info
                                               : cdps_[candidate.cdp].file->assets()[candidate.index];
            int score = 0;
            if (info.kuid.version == kuid.version) score += 100;
            if (info.kuid.version > 0) score += 1;
            if (!prefer_kind.empty() && info.kind == prefer_kind) score += 50;
            if (score > best_score) {
                best_score = score;
                if (candidate.tzarc) best = Location{0, candidate.index, true};
                else best = Location{candidate.cdp, candidate.index, false};
            }
        }
        return best;
    }

    bool load_view(const Location location, AssetView& view, std::string& error) const {
        view = AssetView{};
        if (location.tzarc) {
            if (location.index >= tzarc_assets_.size()) {
                error = "asset index out of range";
                return false;
            }
            const auto& record = tzarc_assets_[location.index];
            std::string bytes;
            if (!tzarcs_[record.archive].file->read_range(record.entry.offset, record.entry.size, bytes, error)) return false;
            TzarcDirectory directory;
            bool complete = false;
            std::string directory_error;
            if (!trainz::parse_tzarc_directory(bytes, directory, complete, directory_error) || !complete) {
                error = directory_error.empty() ? "inner tzarc directory is truncated" : directory_error;
                return false;
            }
            const trainz::TzarcEntry* config = nullptr;
            for (const auto& inner : directory.entries) {
                if (lower(basename_of(inner.name)) == "config.chump") {
                    config = &inner;
                    break;
                }
            }
            if (!config || config->offset > bytes.size() || config->size > bytes.size() - config->offset) {
                error = "tzarc asset has no readable config.chump";
                return false;
            }
            trainz::ChumpConfig parsed;
            if (!trainz::parse_chump_config(std::string_view(bytes).substr(config->offset, config->size), parsed, error)) return false;
            view.info = std::move(parsed.info);
            view.tags = std::move(parsed.tags);
            view.memory = std::make_shared<std::string>(std::move(bytes));
            view.compressed = false;
            for (const auto& inner : directory.entries) {
                if (lower(basename_of(inner.name)) == "config.chump") continue;
                view.files.push_back({inner.name, static_cast<std::size_t>(inner.offset), static_cast<std::size_t>(inner.size)});
            }
        } else {
            const auto& file = cdp(location.cdp);
            if (location.index >= file.assets().size()) {
                error = "asset index out of range";
                return false;
            }
            view.cdp = location.cdp;
            view.index = location.index;
            view.info = file.assets()[location.index];
            view.tags = file.asset_tags(location.index, error);
            if (!error.empty()) return false;
            view.compressed = file.is_compressed(view.tags);
            view.files = file.files(view.tags);
        }
        view.path_index.clear();
        view.name_index.clear();
        for (std::size_t i = 0; i < view.files.size(); ++i) {
            const auto key = lower(normalize_rel(view.files[i].path));
            view.path_index.emplace(key, i);
            view.name_index[lower(basename_of(key))].push_back(i);
        }
        return true;
    }

    std::optional<std::string> read(const AssetView& view, const FileRef& ref, std::string& error) const {
        if (view.memory) {
            if (ref.offset > view.memory->size() || ref.size > view.memory->size() - ref.offset) {
                error = "file bytes past the end of the asset";
                return std::nullopt;
            }
            return view.memory->substr(ref.offset, ref.size);
        }
        return cdp(view.cdp).read_file(ref, view.compressed, error);
    }

private:
    struct Cdp {
        fs::path path;
        std::unique_ptr<ChumpFile> file;
    };
    struct Tzarc {
        fs::path path;
        std::unique_ptr<TzarcFile> file;
    };
    struct TzarcAsset {
        std::size_t archive = 0;
        trainz::TzarcEntry entry;
        ChumpAsset info;
    };
    struct Indexed {
        std::size_t cdp = 0;
        std::size_t index = 0;
        bool tzarc = false;
        Kuid kuid;
    };

    static bool read_inner_directory(TzarcFile& file, const trainz::TzarcEntry& entry, TzarcDirectory& directory,
                                     std::string& error) {
        std::uint64_t want = (std::min)(entry.size, std::uint64_t{65536});
        if (want == 0) {
            error = "empty inner tzarc";
            return false;
        }
        while (true) {
            std::string prefix;
            if (!file.read_range(entry.offset, want, prefix, error)) return false;
            bool complete = false;
            std::string directory_error;
            if (trainz::parse_tzarc_directory(prefix, directory, complete, directory_error)) {
                for (const auto& inner : directory.entries) {
                    if (inner.offset > entry.size || inner.size > entry.size - inner.offset) {
                        error = "inner tzarc file runs past the entry";
                        return false;
                    }
                }
                return true;
            }
            if (!directory_error.empty() || want >= entry.size) {
                error = directory_error.empty() ? "inner tzarc directory is truncated" : directory_error;
                return false;
            }
            want = (std::min)(entry.size, want * 2);
        }
    }

    std::vector<Cdp> cdps_;
    std::vector<Tzarc> tzarcs_;
    std::vector<TzarcAsset> tzarc_assets_;
    std::unordered_map<std::string, std::vector<Indexed>> by_key_;
};

struct TextureHeaders {
    std::string primary;
    std::string alpha;
};

TextureHeaders parse_texture_txt(const std::string_view text) {
    TextureHeaders out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string line(text.substr(pos, end - pos));
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        const auto start = line.find_first_not_of(" \t");
        if (start == std::string::npos) continue;
        line.erase(0, start);
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = lower(line.substr(0, eq));
        std::string value = line.substr(eq + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
        if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\'')))
            value = value.substr(1, value.size() - 2);
        if (key == "primary") out.primary = value;
        else if (key == "alpha") out.alpha = value;
    }
    return out;
}

std::vector<std::string> texture_txt_candidates(const std::string& source) {
    const auto base = basename_of(source);
    const auto low = lower(base);
    std::vector<std::string> out;
    if (low.ends_with(".texture.txt")) {
        out.push_back(base);
    } else if (low.ends_with(".texture")) {
        out.push_back(base + ".txt");
        out.push_back(strip_ext(base) + ".texture.txt");
    } else {
        out.push_back(base + ".txt");
        out.push_back(strip_ext(base) + ".texture.txt");
    }
    return out;
}

std::string image_stem_candidate(const std::string& source) {
    const auto base = basename_of(source);
    const auto low = lower(base);
    if (low.ends_with(".texture.txt")) return base.substr(0, base.size() - 12);
    if (low.ends_with(".texture")) return base.substr(0, base.size() - 8);
    if (low.find_last_of('.') != std::string::npos && is_image_extension(extension_of(base))) return base;
    return strip_ext(base);
}

struct RoutePlacement {
    Kuid kuid;
    std::uint32_t uid = 0;
    std::array<char, 4> tag{};
    double east = 0.0, north = 0.0, altitude = 0.0;
    float rotation = 0.0f;
    [[nodiscard]] bool is_signal() const noexcept {
        return tag[0] == 'b' && tag[1] == 'O' && tag[2] == 'g' && tag[3] == 's';
    }
};

struct BoardData {
    int bx = 0, by = 0;
    GndBoard gnd;
    std::vector<std::uint16_t> slot_ground; // slot -> ground entry id
};

struct RouteTrackVertex {
    double east = 0.0, north = 0.0, altitude = 0.0;
};

struct RouteTrackSegment {
    std::uint32_t first = 0, second = 0;
    Kuid kuid;
    std::uint32_t flags = 0;
    float length = 0.0f;
    std::array<float, 3> tangent_first{};
    std::array<float, 3> tangent_second{};
    bool has_tangents = false;
};

struct RouteTrackData {
    std::unordered_map<std::uint32_t, RouteTrackVertex> vertices;
    std::vector<RouteTrackSegment> rail;
    std::vector<RouteTrackSegment> splines; // isroad and other non-rail spline objects
};

struct ServiceData {
    std::vector<std::vector<trainz::Layer>> layers;
    std::vector<trainz::Bookmark> bookmarks;
    std::vector<trainz::Ruler> rulers;
    std::vector<trainz::Vehicle> vehicles;
};

struct GroundEntry {
    std::string key;
    std::string material_path;
};

struct Conversion {
    const Options& options;
    Report& report;
    AssetLibrary library;
    fs::path content;
    fs::path scenes;
    fs::path terrain;
    std::string default_ground_material;
    std::unordered_set<std::string> warnings_seen;

    void warn(std::string message) {
        if (report.warnings.size() >= 5000) return;
        if (!warnings_seen.insert(message).second) return;
        report.warnings.push_back(std::move(message));
    }
};

std::string json_escape(const std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

std::string texture_import_settings(const std::uint32_t max_size) {
    if (max_size == 0) return {};
    return "{ max_size: " + std::to_string(max_size) + " }\n";
}

// A texture larger than `max_size` is decimated (box filter) to PNG; the
// untouched bytes are returned as nullopt when no change is needed.
std::optional<std::pair<std::string, std::string>> downscale_texture(const std::string& bytes, const std::string& name,
                                                                    const std::uint32_t max_size) {
    if (max_size == 0) return std::nullopt;
    const auto ext = extension_of(name);
    if (!is_image_extension(ext) || ext == ".gif" || ext == ".webp") return std::nullopt;
    auto texture = assets::import_image(bytes, ext);
    if (!texture.ok() || texture.image.width == 0 || texture.image.height == 0) return std::nullopt;
    const auto width = texture.image.width, height = texture.image.height;
    if ((std::max)(width, height) <= max_size) return std::nullopt;
    const double scale = static_cast<double>(max_size) / static_cast<double>((std::max)(width, height));
    const auto out_w = static_cast<std::uint32_t>((std::max)(1u, static_cast<unsigned>(std::lround(width * scale))));
    const auto out_h = static_cast<std::uint32_t>((std::max)(1u, static_cast<unsigned>(std::lround(height * scale))));
    std::vector<std::uint8_t> out(static_cast<std::size_t>(out_w) * out_h * 4, 0);
    const auto& in = texture.image.pixels;
    for (std::uint32_t y = 0; y < out_h; ++y) {
        const auto y0 = static_cast<std::uint32_t>(static_cast<std::uint64_t>(y) * height / out_h);
        const auto y1 = (std::max)(y0 + 1, static_cast<std::uint32_t>(static_cast<std::uint64_t>(y + 1) * height / out_h));
        for (std::uint32_t x = 0; x < out_w; ++x) {
            const auto x0 = static_cast<std::uint32_t>(static_cast<std::uint64_t>(x) * width / out_w);
            const auto x1 = (std::max)(x0 + 1, static_cast<std::uint32_t>(static_cast<std::uint64_t>(x + 1) * width / out_w));
            std::uint32_t sum[4]{0, 0, 0, 0};
            std::uint32_t count = 0;
            for (std::uint32_t sy = y0; sy < (std::min)(y1, height); ++sy) {
                for (std::uint32_t sx = x0; sx < (std::min)(x1, width); ++sx) {
                    const auto at = (static_cast<std::size_t>(sy) * width + sx) * 4;
                    if (at + 4 > in.size()) continue;
                    for (int k = 0; k < 4; ++k) sum[k] += in[at + static_cast<std::size_t>(k)];
                    ++count;
                }
            }
            if (count == 0) continue;
            const auto at = (static_cast<std::size_t>(y) * out_w + x) * 4;
            for (int k = 0; k < 4; ++k) out[at + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(sum[k] / count);
        }
    }
    auto png = formats::encode_png(out_w, out_h, out);
    if (png.empty()) return std::nullopt;
    return std::pair{lower(strip_ext(basename_of(name))) + ".png", std::move(png)};
}

class ImageCopier {
public:
    ImageCopier(Conversion& conversion, fs::path folder) : conversion_(conversion), folder_(std::move(folder)) {}

    std::string copy(const std::string& bytes, const std::string& source_name) {
        const auto ext = extension_of(source_name);
        if (!is_image_extension(ext)) return {};
        const auto stem = lower(strip_ext(basename_of(source_name)));
        const auto key = lower(stem + ext);
        if (const auto it = copied_.find(key); it != copied_.end()) return it->second;
        std::string name = stem + ext;
        std::string data = bytes;
        if (const auto changed = downscale_texture(bytes, source_name, conversion_.options.max_texture_size)) {
            name = changed->first;
            data = changed->second;
        }
        int suffix = 1;
        while (used_.count(name)) name = stem + "_" + std::to_string(suffix++) + extension_of(name);
        const auto file = folder_ / from_utf8(name);
        if (!write_bytes(file, data)) {
            conversion_.warn(utf8(file) + ": cannot be written");
            return {};
        }
        if (conversion_.options.max_texture_size != 0)
            write_bytes(folder_ / from_utf8(name + ".import.json5"), texture_import_settings(conversion_.options.max_texture_size));
        used_.insert(name);
        copied_.emplace(key, name);
        conversion_.report.textures_copied++;
        return name;
    }

private:
    Conversion& conversion_;
    fs::path folder_;
    std::unordered_map<std::string, std::string> copied_;
    std::unordered_set<std::string> used_;
};

bool decode_binary_texture(Conversion& conversion, const AssetView& view, const std::string& name, std::string& image_name,
                          std::string& image_bytes) {
    const auto* ref = view.find(name);
    if (!ref) return false;
    std::string error;
    const auto bytes = conversion.library.read(view, *ref, error);
    if (!bytes || bytes->size() < 4 || bytes->substr(0, 4) != "FT2E") return false;
    const auto decoded = trainz::decode_trainz_texture(*bytes);
    if (!decoded.ok) return false;
    auto png = formats::encode_png(decoded.width, decoded.height, decoded.rgba);
    if (png.empty()) return false;
    image_name = strip_ext(basename_of(name)) + ".png";
    image_bytes = std::move(png);
    return true;
}

bool read_binary_trainz_texture(Conversion& conversion, const std::vector<const AssetView*>& views, const std::string& name,
                                std::string& image_name, std::string& image_bytes) {
    for (const auto* view : views) {
        if (!view) continue;
        if (decode_binary_texture(conversion, *view, name, image_name, image_bytes)) return true;
    }
    return false;
}

std::optional<std::string> read_trained_texture(Conversion& conversion, const std::vector<const AssetView*>& views,
                                                const std::string& source, std::string& image_name, std::string& image_bytes) {
    for (const auto* view : views) {
        if (!view) continue;
        for (const auto& txt_name : texture_txt_candidates(source)) {
            std::string error;
            const auto* ref = view->find(txt_name);
            if (!ref) continue;
            const auto text = conversion.library.read(*view, *ref, error);
            if (!text) continue;
            const auto headers = parse_texture_txt(*text);
            if (headers.primary.empty()) continue;
            for (const auto* image_view : views) {
                if (!image_view) continue;
                std::string img_error;
                const auto* image_ref = image_view->find(headers.primary);
                if (!image_ref) continue;
                const auto bytes = conversion.library.read(*image_view, *image_ref, img_error);
                if (!bytes) continue;
                image_name = basename_of(headers.primary);
                image_bytes = *bytes;
                return image_name;
            }
        }
    }
    {
        const auto base = basename_of(source);
        std::vector<std::string> binary_names;
        if (ends_with_ci(base, ".texture")) binary_names.push_back(base);
        const auto stem = strip_ext(base);
        if (!stem.empty()) binary_names.push_back(stem + ".texture");
        std::sort(binary_names.begin(), binary_names.end());
        binary_names.erase(std::unique(binary_names.begin(), binary_names.end()), binary_names.end());
        for (const auto& name : binary_names)
            if (read_binary_trainz_texture(conversion, views, name, image_name, image_bytes)) return image_name;
    }
    std::vector<std::string> names;
    const auto base = basename_of(source);
    if (is_image_extension(extension_of(base))) names.push_back(base);
    const auto stem = image_stem_candidate(source);
    for (const char* ext : image_extensions) names.push_back(stem + ext);
    for (const auto* view : views) {
        if (!view) continue;
        for (const auto& name : names) {
            std::string error;
            const auto* ref = view->find(name);
            if (!ref) continue;
            const auto bytes = conversion.library.read(*view, *ref, error);
            if (!bytes) continue;
            image_name = basename_of(name);
            image_bytes = *bytes;
            return image_name;
        }
    }
    return std::nullopt;
}

struct MeshEntry {
    std::string name;
    std::string mesh;
    std::optional<Kuid> mesh_asset;
    int lod = 0;
    std::string att_parent;
    std::string att;
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};
    float scale = 1.0f;
    int season = -1;
    bool night = false;
    bool auto_create = true;
};

std::vector<MeshEntry> mesh_entries(const std::vector<ChumpTag>& tags) {
    std::vector<MeshEntry> parsed;
    const auto* table = ChumpFile::find_tag(tags, "mesh-table");
    if (table && table->container()) {
        for (const auto& child : table->children) {
            if (!child.container()) continue;
            MeshEntry entry;
            entry.name = child.name;
            for (const auto& tag : child.children) {
                if (tag.name == "mesh" && tag.type == trainz::TagType::string) entry.mesh = tag.text;
                else if (tag.name == "lod-level") {
                    if (tag.type == trainz::TagType::int32) entry.lod = static_cast<int>(tag.integer);
                    else if (tag.type == trainz::TagType::float32) entry.lod = static_cast<int>(tag.number);
                } else if (tag.name == "mesh-asset") {
                    if (tag.type == trainz::TagType::kuid) entry.mesh_asset = tag.kuid;
                    else if (tag.type == trainz::TagType::string) entry.mesh_asset = trainz::parse_kuid(tag.text);
                } else if (tag.name == "att-parent" && tag.type == trainz::TagType::string) {
                    entry.att_parent = tag.text;
                } else if (tag.name == "att" && tag.type == trainz::TagType::string) {
                    entry.att = tag.text;
                } else if (tag.name == "position") {
                    if (tag.type == trainz::TagType::float32) entry.position[0] = static_cast<float>(tag.number);
                    else if (tag.type == trainz::TagType::int32) entry.position[0] = static_cast<float>(tag.integer);
                } else if (tag.name == "mesh-scale") {
                    if (tag.type == trainz::TagType::float32) entry.scale = static_cast<float>(tag.number);
                    else if (tag.type == trainz::TagType::int32) entry.scale = static_cast<float>(tag.integer);
                } else if (tag.name == "mesh-season") {
                    if (tag.type == trainz::TagType::int32) entry.season = static_cast<int>(tag.integer);
                    else if (tag.type == trainz::TagType::float32) entry.season = static_cast<int>(tag.number);
                } else if (tag.name == "night-mesh-base") {
                    entry.night = true;
                } else if (tag.name == "auto-create") {
                    if (tag.type == trainz::TagType::int32) entry.auto_create = tag.integer != 0;
                    else if (tag.type == trainz::TagType::float32) entry.auto_create = tag.number != 0.0;
                }
            }
            if (!entry.mesh.empty()) parsed.push_back(std::move(entry));
        }
    }
    std::vector<MeshEntry> out;
    if (!parsed.empty()) {
        int min_season = 1000;
        for (const auto& entry : parsed)
            if (entry.season >= 0) min_season = (std::min)(min_season, entry.season);
        std::vector<MeshEntry> skipped;
        for (auto& entry : parsed) {
            const bool alternative_season = entry.season >= 0 && entry.season != min_season;
            if (entry.night || !entry.auto_create || alternative_season) {
                skipped.push_back(entry);
                continue;
            }
            out.push_back(std::move(entry));
        }
        if (out.empty()) out = std::move(skipped);
    }
    if (out.empty()) {
        for (const auto& tag : tags) {
            if (tag.name == "mesh" && tag.type == trainz::TagType::string) {
                MeshEntry entry;
                entry.mesh = tag.text;
                out.push_back(std::move(entry));
                break;
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const MeshEntry& a, const MeshEntry& b) { return a.lod < b.lod; });
    return out;
}

// Row-major affine transform in Trainz model axes (x south, y east, z up).
struct ModelTransform {
    float m[12] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};

    static ModelTransform identity() { return ModelTransform{}; }
    static ModelTransform translation(const float x, const float y, const float z) {
        ModelTransform out;
        out.m[3] = x;
        out.m[7] = y;
        out.m[11] = z;
        return out;
    }
    static ModelTransform scaling(const float scale) {
        ModelTransform out;
        out.m[0] = scale;
        out.m[5] = scale;
        out.m[10] = scale;
        return out;
    }
    static ModelTransform rotation_z_degrees(const float degrees) {
        const float angle = degrees * 3.14159265358979323846f / 180.0f;
        const float c = std::cos(angle), s = std::sin(angle);
        ModelTransform out;
        out.m[0] = c; out.m[1] = -s;
        out.m[4] = s; out.m[5] = c;
        return out;
    }
};

ModelTransform compose_transform(const ModelTransform& a, const ModelTransform& b) {
    ModelTransform out;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            out.m[row * 4 + col] = a.m[row * 4 + 0] * b.m[0 * 4 + col] + a.m[row * 4 + 1] * b.m[1 * 4 + col] +
                                   a.m[row * 4 + 2] * b.m[2 * 4 + col];
        }
        out.m[row * 4 + 3] = a.m[row * 4 + 0] * b.m[3] + a.m[row * 4 + 1] * b.m[7] + a.m[row * 4 + 2] * b.m[11] + a.m[row * 4 + 3];
    }
    return out;
}

struct ModelConversion {
    std::string path;
    std::string warning;
    std::array<float, 3> bounds_min{1e30f, 1e30f, 1e30f};
    std::array<float, 3> bounds_max{-1e30f, -1e30f, -1e30f};
    bool has_bounds = false;
};

std::vector<std::pair<double, std::string>> parse_lm_descriptor(const std::string_view text) {
    std::vector<std::pair<double, std::string>> out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto mesh_at = text.find("mesh", pos);
        if (mesh_at == std::string_view::npos) break;
        const auto open = text.find('(', mesh_at + 4);
        const auto close = open == std::string_view::npos ? open : text.find(')', open + 1);
        if (open == std::string_view::npos || close == std::string_view::npos) break;
        std::string threshold(text.substr(open + 1, close - open - 1));
        while (!threshold.empty() && (threshold.front() == ' ' || threshold.front() == '"')) threshold.erase(threshold.begin());
        while (!threshold.empty() && (threshold.back() == ' ' || threshold.back() == '"')) threshold.pop_back();
        double value = 0.0;
        try {
            value = std::stod(threshold);
        } catch (...) {
            pos = close + 1;
            continue;
        }
        const auto brace = text.find('{', close);
        if (brace == std::string_view::npos) break;
        const auto end_brace = text.find('}', brace);
        if (end_brace == std::string_view::npos) break;
        const auto block = text.substr(brace, end_brace - brace);
        const auto name_at = block.find("name");
        if (name_at != std::string_view::npos) {
            const auto eq = block.find('=', name_at + 4);
            const auto quote1 = eq == std::string_view::npos ? eq : block.find('"', eq + 1);
            const auto quote2 = quote1 == std::string_view::npos ? quote1 : block.find('"', quote1 + 1);
            if (quote1 != std::string_view::npos && quote2 != std::string_view::npos && quote2 > quote1 + 1)
                out.emplace_back(value, std::string(block.substr(quote1 + 1, quote2 - quote1 - 1)));
        }
        pos = end_brace + 1;
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    return out;
}

ModelConversion convert_model(Conversion& conversion, const AssetLibrary::Location self_location, const Kuid& requested_kuid) {
    ModelConversion result;
    // Stable addresses: mesh-table entries keep references to these views,
    // and one model may pull several mesh-asset libraries.
    std::deque<AssetView> storage;
    std::vector<std::pair<AssetLibrary::Location, const AssetView*>> loaded_views;
    auto add_view = [&](const AssetLibrary::Location location) -> const AssetView* {
        for (const auto& [known, view] : loaded_views)
            if (known.cdp == location.cdp && known.index == location.index && known.tzarc == location.tzarc) return view;
        AssetView view;
        std::string view_error;
        if (!conversion.library.load_view(location, view, view_error)) return nullptr;
        storage.push_back(std::move(view));
        const AssetView* added = &storage.back();
        loaded_views.emplace_back(location, added);
        return added;
    };
    const AssetView* self = add_view(self_location);
    if (!self) {
        result.warning = "asset tags cannot be parsed";
        return result;
    }
    auto meshes = mesh_entries(self->tags);
    const auto* kind_tag = ChumpFile::find_tag(self->tags, "kind");
    const bool is_signal = kind_tag && lower(kind_tag->text) == "mosignal";
    if (is_signal) {
        // Trainz signal assets carry an invisible `kub` trigger ground triangle.
        meshes.erase(std::remove_if(meshes.begin(), meshes.end(), [](const MeshEntry& entry) {
            return lower(entry.name) == "kub" && lower(basename_of(entry.mesh)).starts_with("point.");
        }), meshes.end());
    }
    if (meshes.empty()) {
        result.warning = "no mesh-table";
        return result;
    }
    struct PartSource {
        MeshEntry entry;
        const AssetView* view = nullptr;
    };
    std::vector<PartSource> sources;
    for (const auto& entry : meshes) {
        const AssetView* source_view = self;
        if (entry.mesh_asset && !(entry.mesh_asset->user == requested_kuid.user && entry.mesh_asset->content == requested_kuid.content)) {
            const auto location = conversion.library.locate(*entry.mesh_asset, "mesh");
            if (!location) {
                conversion.warn("mesh asset " + trainz::kuid_text(*entry.mesh_asset) + " is not in the content archives");
                continue;
            }
            source_view = add_view(*location);
            if (!source_view) continue;
        }
        if (ends_with_ci(entry.mesh, ".lm")) {
            const auto* ref = source_view->find(entry.mesh + ".txt");
            std::string lm_error;
            const auto text = ref ? conversion.library.read(*source_view, *ref, lm_error) : std::nullopt;
            if (text) {
                const auto lods = parse_lm_descriptor(*text);
                for (std::size_t l = 0; l < lods.size() && l < 16; ++l) {
                    MeshEntry lod_entry = entry;
                    lod_entry.mesh = lods[l].second;
                    lod_entry.lod = static_cast<int>(l);
                    sources.push_back({std::move(lod_entry), source_view});
                }
                continue;
            }
        }
        sources.push_back({entry, source_view});
    }
    std::vector<trainz::ImModel> models;
    models.reserve(sources.size());
    std::vector<std::vector<const AssetView*>> contexts;
    contexts.reserve(sources.size());
    std::vector<std::size_t> source_model_index(sources.size(), static_cast<std::size_t>(-1));
    std::unordered_map<std::string, std::size_t> entry_first_model;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const auto* view = sources[i].view;
        const auto& mesh_name = sources[i].entry.mesh;
        const auto* ref = view->find(mesh_name);
        if (!ref) {
            conversion.warn(basename_of(mesh_name) + ": mesh file is not in the asset");
            continue;
        }
        const auto ext = lower(extension_of(mesh_name));
        if (ext != ".im" && ext != ".trainzmesh" && ext != ".srt") {
            conversion.warn(basename_of(mesh_name) + ": unsupported mesh format (" + ext + ")");
            continue;
        }
        std::string read_error;
        const auto bytes = conversion.library.read(*view, *ref, read_error);
        if (!bytes) {
            conversion.warn(basename_of(mesh_name) + ": " + read_error);
            continue;
        }
        trainz::ImModel model;
        if (ext == ".im") model = trainz::parse_im(*bytes);
        else if (ext == ".trainzmesh") model = trainz::parse_trainzmesh(*bytes);
        else model = trainz::parse_srt(*bytes);
        if (!model.ok()) {
            conversion.warn(basename_of(mesh_name) + ": " + model.error);
            continue;
        }
        source_model_index[i] = models.size();
        models.push_back(std::move(model));
        const auto entry_key = lower(sources[i].entry.name);
        if (!entry_key.empty() && !entry_first_model.contains(entry_key)) entry_first_model.emplace(entry_key, source_model_index[i]);
        std::vector<const AssetView*> ctx;
        ctx.push_back(view);
        if (view != self) ctx.push_back(self);
        contexts.push_back(std::move(ctx));
    }
    if (models.empty()) {
        result.warning = "no readable mesh";
        return result;
    }
    // Mesh-table attachment hierarchy: a child entry's mesh sits at an
    // attachment point (ATCH) of its parent entry's mesh.
    std::unordered_map<std::string, const MeshEntry*> entry_by_name;
    for (const auto& entry : meshes) {
        const auto key = lower(entry.name);
        if (!key.empty() && !entry_by_name.contains(key)) entry_by_name.emplace(key, &entry);
    }
    std::unordered_map<std::string, ModelTransform> transform_cache;
    std::unordered_set<std::string> resolving;
    std::function<ModelTransform(const std::string&)> resolve_transform = [&](const std::string& name) -> ModelTransform {
        const auto key = lower(name);
        if (key.empty()) return ModelTransform::identity();
        if (const auto cached = transform_cache.find(key); cached != transform_cache.end()) return cached->second;
        if (resolving.contains(key)) return ModelTransform::identity();
        const auto found = entry_by_name.find(key);
        if (found == entry_by_name.end()) return ModelTransform::identity();
        resolving.insert(key);
        const MeshEntry& entry = *found->second;
        ModelTransform result = compose_transform(
            ModelTransform::translation(entry.position[0], entry.position[1], entry.position[2]),
            ModelTransform::scaling(entry.scale));
        if (!entry.att_parent.empty()) {
            const ModelTransform parent = resolve_transform(entry.att_parent);
            ModelTransform attached; // identity, no att-parent mesh attachment found
            const auto model_it = entry_first_model.find(lower(entry.att_parent));
            if (model_it != entry_first_model.end() && !entry.att.empty()) {
                const auto& parent_model = models[model_it->second];
                for (const auto& attachment : parent_model.attachments) {
                    if (lower(attachment.name) != lower(entry.att)) continue;
                    ModelTransform at;
                    bool finite = true;
                    for (int k = 0; k < 9; ++k) {
                        at.m[(k / 3) * 4 + (k % 3)] = attachment.matrix[k];
                        if (!std::isfinite(attachment.matrix[k])) finite = false;
                    }
                    for (int k = 0; k < 3; ++k) {
                        at.m[k * 4 + 3] = attachment.position[k];
                        if (!std::isfinite(attachment.position[k])) finite = false;
                    }
                    if (finite) attached = at;
                    break;
                }
            }
            result = compose_transform(parent, compose_transform(attached, result));
        }
        resolving.erase(key);
        transform_cache.emplace(key, result);
        return result;
    };
    // DTRE signal shapes face -Z with the bodies' travel along +Z. Trainz
    // signals face -Y in model axes; a +90 degree turn about up maps that
    // front to openRTS -Z ((x,y,z) -> (-y,x,z)).
    const ModelTransform signal_rotation = is_signal ? ModelTransform::rotation_z_degrees(90.0f) : ModelTransform::identity();
    std::vector<ModelTransform> source_transforms(sources.size());
    for (std::size_t i = 0; i < sources.size(); ++i) {
        ModelTransform world = resolve_transform(sources[i].entry.name);
        if (is_signal) world = compose_transform(signal_rotation, world);
        source_transforms[i] = world;
    }
    for (std::size_t i = 0; i < sources.size(); ++i) {
        if (source_model_index[i] == static_cast<std::size_t>(-1)) continue;
        const auto& m = source_transforms[i];
        for (const auto& chunk : models[source_model_index[i]].chunks) {
            for (std::size_t v = 0; v + 2 < chunk.positions.size(); v += 3) {
                const float px = chunk.positions[v];
                const float py = chunk.positions[v + 1];
                const float pz = chunk.positions[v + 2];
                if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) continue;
                const float tx = m.m[0] * px + m.m[1] * py + m.m[2] * pz + m.m[3];
                const float ty = m.m[4] * px + m.m[5] * py + m.m[6] * pz + m.m[7];
                const float tz = m.m[8] * px + m.m[9] * py + m.m[10] * pz + m.m[11];
                // Trainz model axes (x south, y east, z up) to openRTS
                // model space (east, up, north) = (y, z, -x).
                const float ox = ty, oy = tz, oz = -tx;
                const std::array<float, 3> p{ox, oy, oz};
                for (int k = 0; k < 3; ++k) {
                    result.bounds_min[static_cast<std::size_t>(k)] = (std::min)(result.bounds_min[static_cast<std::size_t>(k)], p[static_cast<std::size_t>(k)]);
                    result.bounds_max[static_cast<std::size_t>(k)] = (std::max)(result.bounds_max[static_cast<std::size_t>(k)], p[static_cast<std::size_t>(k)]);
                }
                result.has_bounds = true;
            }
        }
    }
    const auto folder_name = sanitize_kuid(requested_kuid);
    const auto folder_rel = "Models/" + folder_name;
    const auto folder = conversion.content / "Models" / from_utf8(folder_name);
    std::error_code ec;
    fs::create_directories(folder, ec);
    ImageCopier copier(conversion, folder);
    std::vector<trainz::GltfImPart> parts;
    parts.reserve(sources.size());
    for (std::size_t i = 0; i < sources.size(); ++i) {
        if (source_model_index[i] == static_cast<std::size_t>(-1)) continue;
        trainz::GltfImPart part;
        part.model = &models[source_model_index[i]];
        part.lod = sources[i].entry.lod;
        part.name = "part" + std::to_string(parts.size());
        for (int k = 0; k < 12; ++k) part.transform[static_cast<std::size_t>(k)] = source_transforms[i].m[k];
        parts.push_back(part);
    }
    std::vector<std::string> missing_textures;
    auto resolver = [&](const std::string_view source, const std::uint32_t slot_type) -> std::string {
        (void)slot_type;
        std::string image_name;
        std::string image_bytes;
        for (const auto& ctx : contexts) {
            if (read_trained_texture(conversion, ctx, std::string(source), image_name, image_bytes))
                return copier.copy(image_bytes, image_name);
        }
        if (missing_textures.size() < 3) missing_textures.push_back(std::string(source));
        return {};
    };
    const auto written = trainz::write_im_gltf(parts, resolver);
    if (written.json.empty()) {
        result.warning = written.error.empty() ? "glTF could not be written" : written.error;
        return result;
    }
    const auto gltf_file = folder / "model.gltf";
    if (!write_bytes(gltf_file, written.json)) {
        result.warning = utf8(gltf_file) + ": cannot be written";
        return result;
    }
    if (!missing_textures.empty()) {
        std::string joined;
        for (const auto& t : missing_textures) joined += (joined.empty() ? "" : ", ") + t;
        conversion.warn(joined + ": texture not found for " + trainz::kuid_text(requested_kuid));
    }
    result.path = folder_rel + "/model.gltf";
    return result;
}

std::string make_default_ground(Conversion& conversion) {
    const auto folder = conversion.content / "Ground";
    std::vector<std::uint8_t> pixels(4 * 4 * 4);
    for (std::size_t i = 0; i < 16; ++i) {
        pixels[i * 4] = 128;
        pixels[i * 4 + 1] = 130;
        pixels[i * 4 + 2] = 116;
        pixels[i * 4 + 3] = 255;
    }
    write_bytes(folder / "default.png", formats::encode_png(4, 4, pixels));
    if (conversion.options.max_texture_size != 0)
        write_bytes(folder / "default.png.import.json5", texture_import_settings(conversion.options.max_texture_size));
    const std::string material = "{\n    format: \"openrts-material/1\",\n    base_color: \"default.png\",\n    roughness: 0.9,\n    metallic: 0.0,\n}\n";
    write_bytes(folder / "default.material.json5", material);
    return "Ground/default.material.json5";
}

GroundEntry convert_ground(Conversion& conversion, const Kuid& kuid, const std::string& key) {
    GroundEntry result{key, conversion.default_ground_material};
    auto location = conversion.library.locate(kuid, "groundtexture");
    if (!location) location = conversion.library.locate(kuid);
    if (!location) {
        conversion.warn("ground texture " + trainz::kuid_text(kuid) + " is not in the content archives");
        return result;
    }
    AssetView view;
    std::string error;
    if (!conversion.library.load_view(*location, view, error)) return result;
    std::string image_name;
    std::string image_bytes;
    bool done = false;
    const auto* texture_tag = ChumpFile::find_tag(view.tags, "texture");
    if (texture_tag && texture_tag->type == trainz::TagType::string && !texture_tag->text.empty()) {
        std::vector<std::string> candidates{texture_tag->text};
        if (!ends_with_ci(texture_tag->text, ".txt")) candidates.push_back(texture_tag->text + ".txt");
        candidates.push_back(basename_of(texture_tag->text));
        for (const auto& candidate : candidates) {
            const auto* ref = view.find(candidate);
            if (!ref) continue;
            const auto text = conversion.library.read(view, *ref, error);
            if (!text) continue;
            const auto headers = parse_texture_txt(*text);
            if (headers.primary.empty()) continue;
            const auto* image_ref = view.find(headers.primary);
            if (!image_ref) continue;
            const auto bytes = conversion.library.read(view, *image_ref, error);
            if (!bytes) continue;
            image_name = basename_of(headers.primary);
            image_bytes = *bytes;
            done = true;
            break;
        }
    }
    if (!done && texture_tag && texture_tag->type == trainz::TagType::string && !texture_tag->text.empty()) {
        std::vector<std::string> binary_names{basename_of(texture_tag->text)};
        if (!ends_with_ci(binary_names[0], ".texture")) binary_names.push_back(strip_ext(binary_names[0]) + ".texture");
        for (const auto& name : binary_names) {
            if (decode_binary_texture(conversion, view, name, image_name, image_bytes)) {
                done = true;
                break;
            }
        }
    }
    if (!done) {
        // Any binary .texture in the asset (prefer albedo/diffuse).
        std::vector<const FileRef*> binaries;
        for (const auto& ref : view.files) {
            if (ends_with_ci(ref.path, ".texture")) binaries.push_back(&ref);
        }
        std::sort(binaries.begin(), binaries.end(), [](const FileRef* a, const FileRef* b) {
            auto score = [](const std::string& path) {
                const auto base = lower(basename_of(path));
                if (base.find("albedo") != std::string::npos || base.find("diffuse") != std::string::npos) return 3;
                if (base.find("colour") != std::string::npos || base.find("color") != std::string::npos) return 2;
                if (base.find("normal") != std::string::npos || base.find("parameter") != std::string::npos) return 0;
                return 1;
            };
            return score(a->path) > score(b->path);
        });
        for (const auto* ref : binaries) {
            if (decode_binary_texture(conversion, view, ref->path, image_name, image_bytes)) {
                done = true;
                break;
            }
        }
    }
    if (!done) {
        // Any texture.txt in the asset (prefer albedo/diffuse), else its largest image.
        std::vector<const FileRef*> texts;
        for (const auto& ref : view.files) {
            if (ends_with_ci(ref.path, ".texture.txt")) texts.push_back(&ref);
        }
        std::sort(texts.begin(), texts.end(), [](const FileRef* a, const FileRef* b) {
            auto score = [](const std::string& path) {
                const auto base = lower(basename_of(path));
                if (base.find("albedo") != std::string::npos || base.find("diffuse") != std::string::npos) return 2;
                if (base.find("colour") != std::string::npos || base.find("color") != std::string::npos) return 1;
                return 0;
            };
            return score(a->path) > score(b->path);
        });
        for (const auto* ref : texts) {
            const auto text = conversion.library.read(view, *ref, error);
            if (!text) continue;
            const auto headers = parse_texture_txt(*text);
            if (headers.primary.empty()) continue;
            const auto* image_ref = view.find(headers.primary);
            if (!image_ref) continue;
            const auto bytes = conversion.library.read(view, *image_ref, error);
            if (!bytes) continue;
            image_name = basename_of(headers.primary);
            image_bytes = *bytes;
            done = true;
            break;
        }
    }
    if (!done) {
        const FileRef* largest = nullptr;
        for (const auto& ref : view.files) {
            if (!is_image_extension(extension_of(ref.path))) continue;
            if (!largest || ref.size > largest->size) largest = &ref;
        }
        if (largest) {
            const auto bytes = conversion.library.read(view, *largest, error);
            if (bytes) {
                image_name = basename_of(largest->path);
                image_bytes = *bytes;
                done = true;
            }
        }
    }
    if (!done) {
        conversion.warn("ground texture " + trainz::kuid_text(kuid) + ": no image found");
        return result;
    }
    auto stem = key;
    for (auto& c : stem) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c = '_';
    }
    stem = "ground_" + stem;
    auto ext = extension_of(image_name);
    if (!is_image_extension(ext)) ext = ".png";
    std::string image_file = stem + ext;
    std::string image_out = image_bytes;
    if (const auto changed = downscale_texture(image_bytes, image_name, conversion.options.max_texture_size)) {
        image_file = stem + ".png";
        image_out = changed->second;
    }
    const auto material_file = stem + ".material.json5";
    const auto folder = conversion.content / "Ground";
    if (!write_bytes(folder / from_utf8(image_file), image_out)) {
        conversion.warn(utf8(folder / from_utf8(image_file)) + ": cannot be written");
        return result;
    }
    if (conversion.options.max_texture_size != 0)
        write_bytes(folder / from_utf8(image_file + ".import.json5"), texture_import_settings(conversion.options.max_texture_size));
    const std::string material = "{\n    format: \"openrts-material/1\",\n    base_color: \"" + json_escape(image_file) +
                                 "\",\n    roughness: 0.9,\n    metallic: 0.0,\n}\n";
    if (!write_bytes(folder / from_utf8(material_file), material)) return result;
    conversion.report.ground_textures++;
    result.material_path = "Ground/" + material_file;
    return result;
}

std::optional<std::pair<int, int>> parse_mapfile_coords(const std::string& lower_name, const std::string& suffix) {
    if (!lower_name.starts_with("mapfile_") || !lower_name.ends_with(suffix)) return std::nullopt;
    const auto middle = lower_name.substr(8, lower_name.size() - 8 - suffix.size());
    const auto underscore = middle.find('_');
    if (underscore == std::string::npos) return std::nullopt;
    const auto first_text = middle.substr(0, underscore);
    const auto second_text = middle.substr(underscore + 1);
    int first = 0, second = 0;
    const auto r1 = std::from_chars(first_text.data(), first_text.data() + first_text.size(), first);
    const auto r2 = std::from_chars(second_text.data(), second_text.data() + second_text.size(), second);
    if (r1.ec != std::errc{} || r1.ptr != first_text.data() + first_text.size()) return std::nullopt;
    if (r2.ec != std::errc{} || r2.ptr != second_text.data() + second_text.size()) return std::nullopt;
    return std::pair{first, second};
}

struct BoardCoord {
    int bx = 0, by = 0;
    double row_m = 0.0, col_m = 0.0; // metres south of the north edge, east of the west edge
};

BoardCoord board_coords(const double east, const double north) {
    const double south = -north;
    const int by = static_cast<int>(std::floor(east / board_size));
    const int bx = static_cast<int>(std::floor(south / board_size));
    return {bx, by, south - static_cast<double>(bx) * board_size, east - static_cast<double>(by) * board_size};
}

bool sample_board(const BoardData& board, const double row_m, const double col_m, float& out) {
    const int stride = board.gnd.stride;
    if (stride <= 0 || board.gnd.heights.size() != static_cast<std::size_t>(stride) * static_cast<std::size_t>(stride)) return false;
    const double last = static_cast<double>(board.gnd.grid_samples - 1);
    const double r = std::clamp(row_m / board.gnd.spacing, 0.0, last);
    const double c = std::clamp(col_m / board.gnd.spacing, 0.0, last);
    int r0 = static_cast<int>(std::floor(r));
    int c0 = static_cast<int>(std::floor(c));
    if (r0 >= board.gnd.grid_samples - 1) r0 = board.gnd.grid_samples - 2;
    if (c0 >= board.gnd.grid_samples - 1) c0 = board.gnd.grid_samples - 2;
    const double fr = r - r0, fc = c - c0;
    const auto height = [&](const int rr, const int cc) {
        return board.gnd.heights[static_cast<std::size_t>(cc) * static_cast<std::size_t>(stride) + static_cast<std::size_t>(rr)];
    };
    const double top = height(r0, c0) * (1.0 - fc) + height(r0, c0 + 1) * fc;
    const double bottom = height(r0 + 1, c0) * (1.0 - fc) + height(r0 + 1, c0 + 1) * fc;
    out = static_cast<float>(top * (1.0 - fr) + bottom * fr);
    return true;
}

const BoardData* nearest_board(const std::vector<const BoardData*>& candidates, const double east, const double north) {
    const BoardData* best = nullptr;
    double best_distance = 1e300;
    for (const auto* board : candidates) {
        const double centre_east = static_cast<double>(board->by) * board_size + board_size * 0.5;
        const double centre_north = -(static_cast<double>(board->bx) * board_size + board_size * 0.5);
        const double de = east - centre_east, dn = north - centre_north;
        const double distance = de * de + dn * dn;
        if (distance < best_distance) {
            best_distance = distance;
            best = board;
        }
    }
    return best;
}

struct BoardLookup {
    std::unordered_map<std::uint64_t, const BoardData*> map;

    static std::uint64_t key(const int bx, const int by) {
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(bx)) << 32 | static_cast<std::uint32_t>(by);
    }
    [[nodiscard]] const BoardData* find(const int bx, const int by) const {
        const auto it = map.find(key(bx, by));
        return it == map.end() ? nullptr : it->second;
    }
};

const BoardData* board_for(const BoardLookup& lookup, const std::vector<const BoardData*>& candidates, const double east,
                           const double north, double& row_m, double& col_m) {
    const auto bc = board_coords(east, north);
    row_m = bc.row_m;
    col_m = bc.col_m;
    if (const auto* board = lookup.find(bc.bx, bc.by)) return board;
    const auto* fallback = nearest_board(candidates, east, north);
    if (!fallback) return nullptr;
    const double south = -north;
    row_m = south - static_cast<double>(fallback->bx) * board_size;
    col_m = east - static_cast<double>(fallback->by) * board_size;
    return fallback;
}

std::string tile_name(const int tx, const int tz) { return std::to_string(tx) + "_" + std::to_string(tz); }

bool make_terrain_tile(Conversion& conversion, const int tx, const int tz, const BoardLookup& lookup,
                       const std::vector<const BoardData*>& candidates, const std::vector<GroundEntry>& grounds) {
    constexpr int samples = static_cast<int>(assets::terrain_samples);
    constexpr int cells = static_cast<int>(assets::terrain_cells);
    std::vector<float> metres(static_cast<std::size_t>(samples) * samples, 0.0f);
    for (int r = 0; r < samples; ++r) {
        const double local_z = 1024.0 - static_cast<double>(r) * 2.0;
        const double north = static_cast<double>(tz) * tile_size + local_z;
        for (int c = 0; c < samples; ++c) {
            const double local_x = static_cast<double>(c) * 2.0 - 1024.0;
            const double east = static_cast<double>(tx) * tile_size + local_x;
            double row = 0.0, col = 0.0;
            const auto* board = board_for(lookup, candidates, east, north, row, col);
            float height = 0.0f;
            if (board && sample_board(*board, row, col, height)) {
                metres[static_cast<std::size_t>(r) * samples + static_cast<std::size_t>(c)] = height;
            } else {
                metres[static_cast<std::size_t>(r) * samples + static_cast<std::size_t>(c)] = 0.0f;
            }
        }
    }
    const std::size_t cell_count = static_cast<std::size_t>(cells) * cells;
    std::vector<std::uint16_t> primary(cell_count, 0), secondary(cell_count, 0xffff);
    std::vector<std::uint8_t> primary_weight(cell_count, 0), secondary_weight(cell_count, 0);
    std::vector<double> counts(grounds.size(), 0.0);
    const auto ground_at = [&](const BoardData& board, const double row_m, const double col_m, std::uint16_t& out_primary,
                               std::uint16_t& out_secondary, std::uint8_t& out_primary_weight,
                               std::uint8_t& out_secondary_weight) {
        out_primary = 0;
        out_secondary = 0xffff;
        out_primary_weight = 255;
        out_secondary_weight = 0;
        const int last = board.gnd.grid_samples - 1;
        const int row = std::clamp(static_cast<int>(std::llround(row_m / board.gnd.spacing)), 0, last);
        const int col = std::clamp(static_cast<int>(std::llround(col_m / board.gnd.spacing)), 0, last);
        const std::size_t index = static_cast<std::size_t>(col) * static_cast<std::size_t>(board.gnd.stride) + static_cast<std::size_t>(row);
        if (index >= board.gnd.cell_layer.size()) return;
        const int slot = board.gnd.cell_layer[index];
        if (slot >= 0 && static_cast<std::size_t>(slot) < board.slot_ground.size()) {
            const auto id = board.slot_ground[static_cast<std::size_t>(slot)];
            if (id < grounds.size()) out_primary = id;
        }
        out_primary_weight = board.gnd.cell_weight[index];
        const int second = board.gnd.cell_second[index];
        if (second != 255 && second != slot && second >= 0 && static_cast<std::size_t>(second) < board.slot_ground.size()) {
            const auto id = board.slot_ground[static_cast<std::size_t>(second)];
            if (id < grounds.size() && id != out_primary) {
                out_secondary = id;
                out_secondary_weight = board.gnd.cell_second_weight[index];
            }
        }
    };
    for (int cr = 0; cr < cells; ++cr) {
        const double local_z = 1024.0 - (static_cast<double>(cr) + 0.5) * 2.0;
        const double north = static_cast<double>(tz) * tile_size + local_z;
        for (int cc = 0; cc < cells; ++cc) {
            const double local_x = (static_cast<double>(cc) + 0.5) * 2.0 - 1024.0;
            const double east = static_cast<double>(tx) * tile_size + local_x;
            double row = 0.0, col = 0.0;
            const auto* board = board_for(lookup, candidates, east, north, row, col);
            const std::size_t cell = static_cast<std::size_t>(cr) * cells + static_cast<std::size_t>(cc);
            if (!board) continue;
            ground_at(*board, row, col, primary[cell], secondary[cell], primary_weight[cell], secondary_weight[cell]);
            const double pw = primary_weight[cell] != 0 ? primary_weight[cell] : 1.0;
            counts[primary[cell]] += pw;
            if (secondary[cell] != 0xffff) counts[secondary[cell]] += secondary_weight[cell];
        }
    }
    std::vector<std::pair<double, std::uint16_t>> ranked;
    for (std::size_t i = 0; i < counts.size(); ++i)
        if (counts[i] > 0.0) ranked.push_back({counts[i], static_cast<std::uint16_t>(i)});
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (ranked.size() > 8) ranked.resize(8);
    if (ranked.empty()) ranked.push_back({1.0, 0});
    assets::TerrainTile tile;
    tile.tile_x = tx;
    tile.tile_z = tz;
    std::vector<int> slot_of(grounds.size(), -1);
    for (std::size_t i = 0; i < ranked.size(); ++i) {
        const auto id = ranked[i].second;
        slot_of[id] = static_cast<int>(i);
        assets::TerrainLayer layer;
        layer.material = grounds[id].material_path;
        layer.tiling = 10.0f;
        layer.height_blend = 0.0f;
        tile.layers.push_back(std::move(layer));
    }
    std::vector<std::uint8_t> weights0(cell_count * 4, 0), weights1;
    if (ranked.size() > 4) weights1.assign(cell_count * 4, 0);
    const auto set_channel = [&](const std::size_t cell, const int slot, const std::uint8_t value) {
        if (slot < 4) weights0[cell * 4 + static_cast<std::size_t>(slot)] = value;
        else if (slot < 8 && !weights1.empty()) weights1[cell * 4 + static_cast<std::size_t>(slot - 4)] = value;
    };
    for (std::size_t cell = 0; cell < cell_count; ++cell) {
        int p = slot_of[primary[cell]];
        if (p < 0) p = 0;
        int s = secondary[cell] == 0xffff ? -1 : slot_of[secondary[cell]];
        if (s == p) s = -1;
        const int wp = primary_weight[cell] != 0 ? primary_weight[cell] : 1;
        const int ws = secondary_weight[cell];
        if (s >= 0 && ws > 0) {
            const int total = wp + ws;
            const auto first = static_cast<std::uint8_t>(std::clamp((wp * 255 + total / 2) / total, 0, 255));
            set_channel(cell, p, first);
            set_channel(cell, s, static_cast<std::uint8_t>(255 - first));
        } else {
            set_channel(cell, p, 255);
        }
    }
    if (!assets::set_terrain_heights(tile, metres)) return false;
    tile.weights[0] = std::move(weights0);
    if (!weights1.empty()) tile.weights[1] = std::move(weights1);
    const auto sources = assets::terrain_tile_sources(tile);
    const auto stem = tile_name(tx, tz);
    bool written = write_bytes(conversion.terrain / from_utf8(stem + ".terrain.json5"), sources.description);
    for (const auto& [file, bytes] : sources.files)
        written = write_bytes(conversion.terrain / from_utf8(file), bytes) && written;
    return written;
}

// Track and signals: each rail chain is sampled from the Trainz spline
// segments' cubic Hermite curves and fitted to openRTS alignment arcs; the
// signals stand on those chains as TrackSignals with a generated sigcfg and
// sigscr, so the DTRE signal system runs them. Non-rail splines (roads,
// catenary wires and other kind-track splines) become light ribbon models.
namespace {

constexpr double track_pi = 3.14159265358979323846;
constexpr double track_degrees = track_pi / 180.0;
// Models are converted with the signal convention baked in (body +Z along
// the train's travel, lenses facing -Z), so the attachment turns nothing.
constexpr float signal_model_turn_degrees = 0.0f;

glm::dvec3 world_of(const RouteTrackVertex& v) { return {v.east, v.altitude, v.north}; }

// Board-local tangent (x south, y east, z up) to route axes (east, up, north).
glm::dvec3 tangent_world(const std::array<float, 3>& t) { return {t[1], t[2], -t[0]}; }

glm::dvec3 hermite_at(const glm::dvec3& p0, const glm::dvec3& p1, const glm::dvec3& t0, const glm::dvec3& t1_back,
                      const double chord, const double u) {
    const double u2 = u * u, u3 = u2 * u;
    const double h00 = 2.0 * u3 - 3.0 * u2 + 1.0;
    const double h10 = u3 - 2.0 * u2 + u;
    const double h01 = -2.0 * u3 + 3.0 * u2;
    const double h11 = u3 - u2;
    return h00 * p0 + (h10 * chord) * t0 + h01 * p1 + (h11 * chord) * (-t1_back);
}

std::vector<glm::dvec3> sample_curve(const RouteTrackSegment& segment, const glm::dvec3& p0, const glm::dvec3& p1,
                                     const double tolerance = 0.005, const double step = 2.0, const int max_count = 256) {
    const double chord = glm::length(p1 - p0);
    if (!segment.has_tangents || chord < 1e-4) return {p0, p1};
    const glm::dvec3 t0 = tangent_world(segment.tangent_first);
    const glm::dvec3 t1_back = tangent_world(segment.tangent_second);
    const auto eval = [&](const double u) { return hermite_at(p0, p1, t0, t1_back, chord, u); };
    const glm::dvec3 axis = p1 - p0;
    double deviation = 0.0;
    for (const double u : {0.25, 0.5, 0.75}) {
        const glm::dvec3 q = eval(u);
        const double t = glm::dot(q - p0, axis) / (chord * chord);
        deviation = (std::max)(deviation, glm::length(q - (p0 + t * axis)));
    }
    if (deviation < tolerance) return {p0, p1};
    const double arc_length = segment.length > chord ? segment.length : chord;
    const int count = std::clamp(static_cast<int>(std::ceil(arc_length / step)), 4, max_count);
    std::vector<glm::dvec3> out;
    out.reserve(static_cast<std::size_t>(count) + 1);
    for (int i = 0; i <= count; ++i) out.push_back(eval(static_cast<double>(i) / count));
    out.front() = p0;
    out.back() = p1;
    return out;
}

struct PlanSample {
    glm::dvec2 position{0.0};
    double heading = 0.0;
};

glm::dvec2 plan_ahead(const double heading) { return {std::sin(heading), std::cos(heading)}; }
glm::dvec2 plan_right(const double heading) { return {std::cos(heading), -std::sin(heading)}; }
double plan_heading(const glm::dvec2& v) { return std::atan2(v.x, v.y); }

std::vector<track::AlignmentPoint> fit_plan(const std::vector<PlanSample>& samples) {
    std::vector<track::AlignmentPoint> out;
    if (samples.size() < 2) return out;
    constexpr double tolerance = 0.02;
    constexpr double heading_tolerance = 0.004;
    constexpr double max_turn = track_pi / 4.0;
    constexpr double straight_length = 1e-5;
    constexpr double max_radius = 1e6;
    struct Arc {
        glm::dvec2 start{0.0}, end{0.0};
        double heading = 0.0, half = 0.0, chord = 0.0;
        std::size_t from = 0, to = 0;
    };
    const std::size_t n = samples.size();
    glm::dvec2 at = samples[0].position;
    double heading = samples[0].heading;
    const auto arc_to = [&](const std::size_t a, const std::size_t b, Arc& arc, const bool forced) {
        const glm::dvec2 chord_vec = samples[b].position - at;
        const double length = glm::length(chord_vec);
        if (length < 1e-9) return false;
        const glm::dvec2 dir = plan_ahead(heading);
        const bool straight = std::abs(dir.x * chord_vec.y - dir.y * chord_vec.x) < straight_length && glm::dot(chord_vec, dir) > 0.0;
        const double half = straight ? 0.0 : track::wrap_angle(plan_heading(chord_vec) - heading);
        if (!forced && std::abs(half) > max_turn / 2.0) return false;
        if (!forced && std::abs(track::wrap_angle(heading + 2.0 * half - samples[b].heading)) > heading_tolerance) return false;
        if (!forced && !straight && length / (2.0 * std::sin(std::abs(half))) > max_radius) return false;
        double worst = 0.0;
        const double radius = straight ? 0.0 : length / (2.0 * std::sin(std::abs(half)));
        const glm::dvec2 centre = straight ? glm::dvec2(0.0) : at + radius * (half > 0.0 ? plan_right(heading) : -plan_right(heading));
        for (std::size_t j = a + 1; j < b; ++j) {
            const glm::dvec2 q = samples[j].position;
            const double d = straight ? std::abs(dir.x * (q.y - at.y) - dir.y * (q.x - at.x)) : std::abs(glm::length(q - centre) - radius);
            worst = (std::max)(worst, d);
            if (!forced && worst > tolerance) return false;
        }
        const glm::dvec2 end = straight ? at + glm::dot(chord_vec, dir) * dir : samples[b].position;
        arc = {at, end, heading, half, straight ? glm::dot(chord_vec, dir) : length, a, b};
        return true;
    };
    std::vector<Arc> arcs;
    std::size_t a = 0;
    while (a + 1 < n) {
        Arc best, trial;
        std::size_t good = a + 1;
        if (!arc_to(a, good, best, false)) arc_to(a, good, best, true);
        std::size_t bad = n;
        while (good + 1 < n) {
            const std::size_t next = (std::min)(n - 1, a + 2 * (good - a));
            if (arc_to(a, next, trial, false)) {
                good = next;
                best = trial;
                if (next == n - 1) break;
            } else {
                bad = next;
                break;
            }
        }
        while (bad < n && bad - good > 1) {
            const std::size_t mid = (good + bad) / 2;
            if (arc_to(a, mid, trial, false)) {
                good = mid;
                best = trial;
            } else {
                bad = mid;
            }
        }
        arcs.push_back(best);
        at = best.end;
        heading = track::wrap_angle(heading + 2.0 * best.half);
        a = good;
    }
    out.push_back({samples[0].position, 0.0, 0.0, 0.0, 0.0f});
    for (const auto& arc : arcs) {
        if (std::abs(arc.half) < 1e-9) continue;
        const double radius = arc.chord / (2.0 * std::sin(std::abs(arc.half)));
        if (radius > max_radius) continue;
        const double tangent = arc.chord / (2.0 * std::cos(arc.half));
        track::AlignmentPoint p;
        p.position = arc.start + tangent * plan_ahead(arc.heading);
        p.radius = radius;
        out.push_back(p);
    }
    out.push_back({samples.back().position, 0.0, 0.0, 0.0, 0.0f});
    return out;
}

struct ChainPoint {
    glm::dvec3 p{0.0};
    double sigma = 0.0;
};

struct ChainSpan {
    glm::dvec3 a{0.0}, b{0.0};
    glm::dvec2 dir{0.0}; // path direction unit (east, north)
    double sigma0 = 0.0, sigma1 = 0.0;
    int spline_sign = 1;
};

struct BuiltChain {
    scene::Object* object = nullptr;
    double length = 0.0;
    std::vector<ChainSpan> spans;
};

struct SplineModelTile {
    std::string path;
};

struct SignalAssetInfo {
    double trackside = 1.0;
    bool loaded = false;
};

std::string signal_type_name(const std::string& key) {
    std::string out = "Trainz_";
    for (const char c : key) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) out.push_back(c);
        else out.push_back('_');
    }
    return out;
}

std::string light_texture_png() {
    std::vector<std::uint8_t> pixels(32 * 32 * 4, 0);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            const double dx = (x - 15.5) / 15.5, dy = (y - 15.5) / 15.5;
            const double d = std::sqrt(dx * dx + dy * dy);
            const double a = std::clamp(1.0 - d, 0.0, 1.0);
            const auto at = (static_cast<std::size_t>(y) * 32 + x) * 4;
            pixels[at + 0] = 255;
            pixels[at + 1] = 255;
            pixels[at + 2] = 255;
            pixels[at + 3] = static_cast<std::uint8_t>(std::lround(255.0 * a * a));
        }
    }
    return formats::encode_png(32, 32, pixels);
}

void write_signal_files(Conversion& conversion,
                        const std::unordered_map<std::string, std::pair<std::string, std::array<float, 6>>>& types) {
    if (types.empty()) return;
    std::ostringstream cfg;
    cfg << "SIMISA@@@@@@@@@@JINX0T1t______\r\n\r\n";
    cfg << "LightTextures (\r\n\tLightTex ( DTRE_Signal \"dtre_signal.png\" )\r\n)\r\n";
    cfg << "LightsTab (\r\n"
           "\tLightTabEntry ( red Colour ( 255 255 40 40 ) )\r\n"
           "\tLightTabEntry ( yellow Colour ( 255 255 255 0 ) )\r\n"
           "\tLightTabEntry ( green Colour ( 255 40 255 40 ) )\r\n"
           ")\r\n";
    cfg << "SignalTypes (\r\n";
    for (const auto& [type_key, entry] : types) {
        (void)type_key;
        const auto& bounds = entry.second;
        const float height = (std::max)(0.2f, bounds[4] - bounds[1]);
        const float cx = 0.5f * (bounds[0] + bounds[3]);
        const float top = bounds[4] - 0.35f;
        const float front = bounds[2] - 0.04f;
        const float step = (std::min)(0.36f, (std::max)(0.16f, height * 0.05f));
        const std::array<std::array<float, 3>, 3> local{{
            {cx, top, front},
            {cx, top - step, front},
            {cx, top - 2.0f * step, front},
        }};
        cfg << "\tSignalType ( \"" << entry.first << "\" SignalFnType ( NORMAL ) SignalLightTex ( DTRE_Signal )\r\n"
               "\t\tSignalLights (\r\n";
        const char* colours[3] = {"red", "yellow", "green"};
        for (int i = 0; i < 3; ++i) {
            const float px = -local[static_cast<std::size_t>(i)][0];
            const float py = local[static_cast<std::size_t>(i)][1];
            const float pz = -local[static_cast<std::size_t>(i)][2];
            cfg << "\t\t\tSignalLight ( " << i << " \"" << colours[i] << "\" Position ( " << px << ' ' << py << ' ' << pz
                << " ) Radius ( 0.22 ) )\r\n";
        }
        cfg << "\t\t)\r\n"
               "\t\tSignalDrawStates (\r\n"
               "\t\t\tSignalDrawState ( 0 \"stop\" DrawLights ( DrawLight ( 0 ) ) )\r\n"
               "\t\t\tSignalDrawState ( 1 \"approach\" DrawLights ( DrawLight ( 1 ) ) )\r\n"
               "\t\t\tSignalDrawState ( 2 \"clear\" DrawLights ( DrawLight ( 2 ) ) )\r\n"
               "\t\t)\r\n"
               "\t\tSignalAspects (\r\n"
               "\t\t\tSignalAspect ( STOP \"stop\" )\r\n"
               "\t\t\tSignalAspect ( APPROACH_1 \"approach\" )\r\n"
               "\t\t\tSignalAspect ( CLEAR_1 \"clear\" )\r\n"
               "\t\t)\r\n"
               "\t\tSignalNumClearAhead ( 2 )\r\n"
               "\t)\r\n";
    }
    cfg << ")\r\n";
    cfg << "SignalShapes (\r\n\tSignalShape ( model.gltf \"DTRE Trainz signal\" SignalSubObjs (\r\n"
           "\t\tSignalSubObj ( 0 \"head\" \"Head\" SigSubType ( SIGNAL_HEAD ) )\r\n"
           "\t) )\r\n)\r\n";
    cfg << "ScriptFiles (\r\n\tScriptFile ( \"sigscr.dat\" )\r\n)\r\n";

    std::ostringstream scr;
    scr << "SIMISA@@@@@@@@@@JINX0S1t______\r\n\r\n";
    for (const auto& [type_key, entry] : types) {
        (void)type_key;
        scr << "SCRIPT " << entry.first << "\r\n\r\n"
               "extern float block_state();\r\n"
               "extern float route_set();\r\n"
               "extern float next_sig_lr();\r\n"
               "extern float def_draw_state();\r\n"
               "extern float state;\r\n"
               "extern float draw_state;\r\n"
               "float next_state;\r\n"
               "state = SIGASP_STOP;\r\n"
               "if (block_state(0) == BLOCK_CLEAR) {\r\n"
               "    if (route_set(0)) {\r\n"
               "        next_state = next_sig_lr(SIGFN_NORMAL);\r\n"
               "        if (next_state == SIGASP_STOP || next_state == SIGASP_APPROACH_1 || next_state == SIGASP_APPROACH_2) {\r\n"
               "            state = SIGASP_APPROACH_1;\r\n"
               "        } else {\r\n"
               "            state = SIGASP_CLEAR_1;\r\n"
               "        }\r\n"
               "    }\r\n"
               "}\r\n"
               "draw_state = def_draw_state(state);\r\n\r\n";
    }
    const auto content = conversion.content;
    write_bytes(content / "sigcfg.dat", cfg.str());
    write_bytes(content / "sigscr.dat", scr.str());
    const auto png = light_texture_png();
    if (!png.empty()) write_bytes(content / "TEXTURES" / "dtre_signal.png", png);
    if (conversion.options.max_texture_size != 0)
        write_bytes(content / "TEXTURES" / "dtre_signal.png.import.json5", texture_import_settings(conversion.options.max_texture_size));
}

} // namespace

void convert_track_scene(Conversion& conversion, const RouteTrackData& data, const std::vector<RoutePlacement>& placements,
                         const std::unordered_map<std::string, std::string>& model_paths,
                         const std::unordered_map<std::string, ModelConversion>& model_meta) {
    if (data.rail.empty()) return;
    std::unordered_map<std::uint32_t, int> index_of;
    std::vector<glm::dvec3> positions;
    std::vector<const RouteTrackSegment*> segment_of;
    const auto vertex_index = [&](const std::uint32_t id) -> int {
        if (const auto found = index_of.find(id); found != index_of.end()) return found->second;
        const auto found = data.vertices.find(id);
        if (found == data.vertices.end()) return -1;
        const int index = static_cast<int>(positions.size());
        positions.push_back(world_of(found->second));
        index_of.emplace(id, index);
        return index;
    };
    std::size_t missing_vertices = 0;
    struct RawEdge {
        int a = 0, b = 0;
        const RouteTrackSegment* segment = nullptr;
    };
    std::vector<RawEdge> raw_edges;
    for (const auto& segment : data.rail) {
        const int a = vertex_index(segment.first);
        const int b = vertex_index(segment.second);
        if (a < 0 || b < 0) {
            ++missing_vertices;
            continue;
        }
        if (a == b) continue;
        raw_edges.push_back({a, b, &segment});
    }
    if (raw_edges.empty()) return;
    constexpr double cell = 0.5;
    std::vector<int> parent(positions.size());
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    const auto find_root = [&](int a) {
        while (parent[static_cast<std::size_t>(a)] != a) {
            parent[static_cast<std::size_t>(a)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(a)])];
            a = parent[static_cast<std::size_t>(a)];
        }
        return a;
    };
    const auto unite = [&](const int a, const int b) {
        const int ra = find_root(a), rb = find_root(b);
        if (ra != rb) parent[static_cast<std::size_t>(rb)] = ra;
    };
    std::map<std::array<int, 3>, std::vector<int>> grid;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto& p = positions[i];
        const std::array<int, 3> at{static_cast<int>(std::floor(p.x / cell)), static_cast<int>(std::floor(p.y / cell)),
                                    static_cast<int>(std::floor(p.z / cell))};
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dz = -1; dz <= 1; ++dz) {
                    const auto found = grid.find({at[0] + dx, at[1] + dy, at[2] + dz});
                    if (found == grid.end()) continue;
                    for (const int other : found->second) {
                        const auto& q = positions[static_cast<std::size_t>(other)];
                        if (glm::length(p - q) < cell) unite(static_cast<int>(i), other);
                    }
                }
        grid[at].push_back(static_cast<int>(i));
    }
    struct Cluster {
        glm::dvec3 p{0.0};
        glm::dvec3 sum{0.0};
        int count = 0;
    };
    std::vector<Cluster> clusters;
    std::vector<int> cluster_of(positions.size(), 0);
    std::unordered_map<int, int> root_to_cluster;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const int root = find_root(static_cast<int>(i));
        auto [it, inserted] = root_to_cluster.emplace(root, static_cast<int>(clusters.size()));
        if (inserted) clusters.emplace_back();
        const int c = it->second;
        cluster_of[i] = c;
        auto& cluster = clusters[static_cast<std::size_t>(c)];
        cluster.sum += positions[i];
        ++cluster.count;
    }
    for (auto& cluster : clusters) cluster.p = cluster.sum / static_cast<double>(cluster.count);
    struct Edge {
        int a = 0, b = 0;
        char forward_segment = 0;
        const RouteTrackSegment* segment = nullptr;
        std::vector<glm::dvec3> samples;
    };
    std::vector<Edge> edges;
    for (const auto& raw : raw_edges) {
        const int ca = cluster_of[static_cast<std::size_t>(raw.a)], cb = cluster_of[static_cast<std::size_t>(raw.b)];
        if (ca == cb) continue;
        Edge edge;
        edge.a = ca;
        edge.b = cb;
        edge.segment = raw.segment;
        edge.samples = sample_curve(*raw.segment, clusters[static_cast<std::size_t>(ca)].p, clusters[static_cast<std::size_t>(cb)].p);
        edges.push_back(std::move(edge));
    }
    if (edges.empty()) return;
    std::vector<std::vector<int>> adjacent(clusters.size());
    for (std::size_t ei = 0; ei < edges.size(); ++ei) {
        adjacent[static_cast<std::size_t>(edges[ei].a)].push_back(static_cast<int>(ei));
        adjacent[static_cast<std::size_t>(edges[ei].b)].push_back(static_cast<int>(ei));
    }
    scene::Scene track_scene;
    std::size_t alignment_count = 0;
    struct ChainEnd {
        scene::Object* object = nullptr;
        std::uint32_t connector = 0;
    };
    std::vector<std::vector<ChainEnd>> end_links(clusters.size());
    std::vector<BuiltChain> chains;
    const auto make_chain = [&](const std::vector<std::pair<int, bool>>& steps, const int start_cluster) {
        if (steps.empty()) return;
        std::vector<ChainPoint> points;
        std::vector<ChainSpan> spans;
        double sigma = 0.0;
        for (std::size_t si = 0; si < steps.size(); ++si) {
            const auto& [edge_index, forward] = steps[si];
            const auto& edge = edges[static_cast<std::size_t>(edge_index)];
            std::vector<glm::dvec3> samples = edge.samples;
            if (!forward) std::reverse(samples.begin(), samples.end());
            if (samples.size() < 2) continue;
            if (!points.empty()) {
                const double gap = glm::length(points.back().p - samples.front());
                if (gap > 1e-4) {
                    // Different clusters merged or snapping: bridge the tiny gap.
                    sigma += std::hypot(samples.front().x - points.back().p.x, samples.front().z - points.back().p.z);
                    ChainSpan bridge;
                    bridge.a = points.back().p;
                    bridge.b = samples.front();
                    const double dx = bridge.b.x - bridge.a.x, dz = bridge.b.z - bridge.a.z;
                    const double len = std::hypot(dx, dz);
                    if (len > 1e-9) bridge.dir = {dx / len, dz / len};
                    bridge.sigma0 = points.back().sigma;
                    bridge.sigma1 = sigma;
                    bridge.spline_sign = forward ? 1 : -1;
                    spans.push_back(bridge);
                    points.push_back({samples.front(), sigma});
                }
            } else {
                points.push_back({samples.front(), 0.0});
            }
            for (std::size_t k = 1; k < samples.size(); ++k) {
                const auto prev = points.back().p;
                const auto next = samples[k];
                const double dx = next.x - prev.x, dz = next.z - prev.z;
                const double len = std::hypot(dx, dz);
                if (len < 1e-6) continue;
                const double next_sigma = sigma + len;
                ChainSpan span;
                span.a = prev;
                span.b = next;
                span.dir = {dx / len, dz / len};
                span.sigma0 = sigma;
                span.sigma1 = next_sigma;
                span.spline_sign = forward ? 1 : -1;
                spans.push_back(span);
                sigma = next_sigma;
                points.push_back({next, sigma});
            }
        }
        if (points.size() < 2 || sigma < 1e-4) return;
        auto& object = track_scene.create("track " + std::to_string(alignment_count));
        const auto& start = clusters[static_cast<std::size_t>(start_cluster)].p;
        object.transform().position = start;
        std::vector<PlanSample> plan_samples;
        plan_samples.reserve(points.size());
        for (std::size_t i = 0; i < points.size(); ++i) {
            PlanSample ps;
            ps.position = {points[i].p.x - start.x, points[i].p.z - start.z};
            glm::dvec2 dir{0.0};
            if (i == 0) dir = spans.front().dir;
            else if (i + 1 == points.size()) dir = spans.back().dir;
            else {
                const auto d = points[i + 1].p - points[i - 1].p;
                const double len = std::hypot(d.x, d.z);
                dir = len > 1e-9 ? glm::dvec2{d.x / len, d.z / len} : spans[i].dir;
            }
            ps.heading = plan_heading(dir);
            plan_samples.push_back(ps);
        }
        auto alignment_points = fit_plan(plan_samples);
        if (alignment_points.size() < 2) {
            alignment_points = {{plan_samples.front().position, 0.0, 0.0, 0.0, 0.0f},
                                {plan_samples.back().position, 0.0, 0.0, 0.0, 0.0f}};
        }
        auto& alignment = object.add<track::TrackAlignment>();
        alignment.points = alignment_points;
        const auto plan = track::plan_alignment(alignment.points);
        const double plan_length = plan.length > 0.0 ? plan.length : sigma;
        const double scale = sigma > 1e-6 ? plan_length / sigma : 1.0;
        for (auto& span : spans) {
            span.sigma0 *= scale;
            span.sigma1 *= scale;
        }
        // The vertical profile: straight grades through the sampled heights
        // within a centimetre.
        std::vector<ChainPoint> profile_points;
        profile_points.reserve(points.size());
        for (const auto& p : points) profile_points.push_back({p.p, p.sigma * scale});
        const auto height_at = [&](const std::size_t j) { return profile_points[j].p.y - start.y; };
        const auto line_fits = [&](const std::size_t from, const std::size_t to) {
            const double s0 = profile_points[from].sigma, s1 = profile_points[to].sigma;
            const double h0 = height_at(from), h1 = height_at(to);
            if (!(s1 > s0)) return true;
            for (std::size_t j = from + 1; j < to; ++j) {
                const double h = h0 + (h1 - h0) * (profile_points[j].sigma - s0) / (s1 - s0);
                if (std::abs(h - height_at(j)) > 0.01) return false;
            }
            return true;
        };
        alignment.profile.push_back({0.0, 0.0, 0.0});
        std::size_t a = 0;
        while (a + 1 < profile_points.size()) {
            std::size_t good = a + 1, bad = profile_points.size();
            while (good + 1 < profile_points.size()) {
                const std::size_t next = (std::min)(profile_points.size() - 1, a + 2 * (good - a));
                if (line_fits(a, next)) {
                    good = next;
                    if (next == profile_points.size() - 1) break;
                } else {
                    bad = next;
                    break;
                }
            }
            while (bad < profile_points.size() && bad - good > 1) {
                const std::size_t mid = (good + bad) / 2;
                if (line_fits(a, mid)) good = mid;
                else bad = mid;
            }
            alignment.profile.push_back({profile_points[good].sigma, height_at(good), 0.0});
            a = good;
        }
        alignment.profile.back().chainage = plan_length;
        end_links[static_cast<std::size_t>(start_cluster)].push_back({&object, 0});
        const int end_cluster = steps.back().second ? edges[static_cast<std::size_t>(steps.back().first)].b
                                                     : edges[static_cast<std::size_t>(steps.back().first)].a;
        end_links[static_cast<std::size_t>(end_cluster)].push_back({&object, 1});
        BuiltChain chain;
        chain.object = &object;
        chain.length = plan_length;
        chain.spans = std::move(spans);
        chains.push_back(std::move(chain));
        ++alignment_count;
    };
    std::vector<char> visited(edges.size(), 0);
    for (std::size_t c = 0; c < clusters.size(); ++c) {
        if (adjacent[c].size() == 2 || adjacent[c].empty()) continue;
        for (const int first_edge : adjacent[c]) {
            if (visited[static_cast<std::size_t>(first_edge)]) continue;
            std::vector<std::pair<int, bool>> steps;
            int current_node = static_cast<int>(c), current_edge = first_edge;
            int guard = 0;
            while (current_edge >= 0 && !visited[static_cast<std::size_t>(current_edge)] &&
                   ++guard <= static_cast<int>(edges.size()) + 1) {
                visited[static_cast<std::size_t>(current_edge)] = 1;
                const auto& edge = edges[static_cast<std::size_t>(current_edge)];
                const bool forward = edge.a == current_node;
                steps.emplace_back(current_edge, forward);
                const int next = forward ? edge.b : edge.a;
                if (adjacent[static_cast<std::size_t>(next)].size() != 2) break;
                const int next_edge =
                    adjacent[static_cast<std::size_t>(next)][0] == current_edge ? adjacent[static_cast<std::size_t>(next)][1]
                                                                               : adjacent[static_cast<std::size_t>(next)][0];
                current_node = next;
                current_edge = next_edge;
                if (visited[static_cast<std::size_t>(current_edge)]) break;
            }
            make_chain(steps, static_cast<int>(c));
        }
    }
    std::size_t loop_chains = 0;
    for (std::size_t ei = 0; ei < edges.size(); ++ei) {
        if (visited[ei]) continue;
        std::vector<std::pair<int, bool>> steps;
        const auto& first = edges[ei];
        int start = first.a;
        int current_node = start, current_edge = static_cast<int>(ei);
        bool closed = false;
        int guard = 0;
        while (current_edge >= 0 && !visited[static_cast<std::size_t>(current_edge)] &&
               ++guard <= static_cast<int>(edges.size()) + 1) {
            visited[static_cast<std::size_t>(current_edge)] = 1;
            const auto& edge = edges[static_cast<std::size_t>(current_edge)];
            const bool forward = edge.a == current_node;
            steps.emplace_back(current_edge, forward);
            const int next = forward ? edge.b : edge.a;
            if (next == start) {
                closed = true;
                break;
            }
            if (adjacent[static_cast<std::size_t>(next)].size() != 2) break;
            const int next_edge =
                adjacent[static_cast<std::size_t>(next)][0] == current_edge ? adjacent[static_cast<std::size_t>(next)][1]
                                                                           : adjacent[static_cast<std::size_t>(next)][0];
            current_node = next;
            current_edge = next_edge;
            if (visited[static_cast<std::size_t>(current_edge)]) break;
        }
        if (closed) ++loop_chains;
        make_chain(steps, start);
    }
    if (alignment_count == 0) return;
    int junction_count = 0;
    std::set<std::string> pieces_written;
    for (std::size_t c = 0; c < clusters.size(); ++c) {
        auto& links = end_links[c];
        if (links.size() == 2 && links[0].object != links[1].object) {
            track::join(*links[0].object, links[0].connector, *links[1].object, links[1].connector);
            continue;
        }
        if (links.size() < 3) continue;
        const int degree = static_cast<int>(links.size());
        const std::string piece_name = "trainz_junction_" + std::to_string(degree) + ".trackpiece.json5";
        const std::string piece_rel = "Track/" + piece_name;
        if (pieces_written.insert(piece_rel).second) {
            track::TrackPieceDefinition piece;
            piece.name = "Trainz junction " + std::to_string(degree);
            piece.gauge = 1.524f;
            piece.connectors.assign(static_cast<std::size_t>(degree), track::PieceConnector{{0.0f, 0.0f, 0.0f}, 0.0f});
            for (int k = 1; k < degree; ++k) {
                track::PiecePath path;
                path.start = {0.0f, 0.0f, 0.0f};
                path.heading = 0.0f;
                track::PieceElement element;
                element.kind = track::ElementKind::straight;
                element.length = 0.001f;
                path.elements.push_back(element);
                path.from = 0;
                path.to = static_cast<std::uint32_t>(k);
                piece.paths.push_back(path);
            }
            piece.main_route = 0;
            if (!write_bytes(conversion.content / "Track" / from_utf8(piece_name), track::save_piece(piece)))
                conversion.warn("track junction piece " + piece_name + " cannot be written");
        }
        auto& junction = track_scene.create("junction " + std::to_string(junction_count));
        const auto& cluster = clusters[c];
        junction.transform().position = cluster.p;
        auto& component = junction.add<track::TrackPiece>();
        component.piece.path = piece_rel;
        component.joints.resize(links.size());
        bool joined = true;
        for (std::size_t k = 0; k < links.size(); ++k)
            joined = track::join(*links[k].object, links[k].connector, junction, static_cast<std::uint32_t>(k)) && joined;
        if (!joined) conversion.warn("track: a junction could not be joined");
        ++junction_count;
    }

    // Signals on the chains: nearest rail span, side against the Trainz
    // spline direction and the asset's trackside sign give the way the
    // trains they govern run; each becomes a DTRE TrackSignal.
    std::size_t signal_count = 0, signal_heads = 0;
    if (!placements.empty() && !model_paths.empty()) {
        std::unordered_map<std::string, SignalAssetInfo> info_cache;
        const auto signal_info = [&](const Kuid& kuid) -> SignalAssetInfo {
            const auto key = trainz::kuid_key(kuid);
            if (const auto found = info_cache.find(key); found != info_cache.end()) return found->second;
            SignalAssetInfo info;
            if (const auto location = conversion.library.locate(kuid, "mosignal")) {
                AssetView view;
                std::string error;
                if (conversion.library.load_view(*location, view, error)) {
                    info.loaded = true;
                    if (const auto* tag = ChumpFile::find_tag(view.tags, "trackside")) {
                        if (tag->type == trainz::TagType::float32) info.trackside = tag->number;
                        else if (tag->type == trainz::TagType::int32) info.trackside = static_cast<double>(tag->integer);
                    }
                }
            }
            info_cache.emplace(key, info);
            return info;
        };
        std::unordered_map<std::string, std::pair<std::string, std::array<float, 6>>> types;
        // Which signal KUIDs have a model; one DTRE type (and script) each.
        for (const auto& placement : placements) {
            if (!placement.is_signal()) continue;
            const auto key = trainz::kuid_key(placement.kuid);
            if (types.contains(key)) continue;
            if (!model_paths.contains(key) || model_paths.at(key).empty()) continue;
            std::array<float, 6> bounds{-0.5f, 0.0f, -0.5f, 0.5f, 5.0f, 0.5f};
            if (const auto found = model_meta.find(key); found != model_meta.end() && found->second.has_bounds) {
                const auto& m = found->second;
                bounds = {m.bounds_min[0], m.bounds_min[1], m.bounds_min[2], m.bounds_max[0], m.bounds_max[1], m.bounds_max[2]};
            }
            types.emplace(key, std::pair{signal_type_name(key), bounds});
        }
        write_signal_files(conversion, types);
        // Spatial grid of rail spans (64 m cells).
        constexpr double signal_cell = 64.0;
        std::unordered_map<long long, std::vector<std::pair<std::size_t, std::size_t>>> span_grid;
        const auto cell_key = [](const long long x, const long long z) { return (x << 32) ^ (z & 0xffffffffLL); };
        for (std::size_t ci = 0; ci < chains.size(); ++ci) {
            for (std::size_t k = 0; k < chains[ci].spans.size(); ++k) {
                const auto& a = chains[ci].spans[k].a;
                const auto& b = chains[ci].spans[k].b;
                const long long x0 = static_cast<long long>(std::floor((std::min)(a.x, b.x) / signal_cell));
                const long long x1 = static_cast<long long>(std::floor((std::max)(a.x, b.x) / signal_cell));
                const long long z0 = static_cast<long long>(std::floor((std::min)(a.z, b.z) / signal_cell));
                const long long z1 = static_cast<long long>(std::floor((std::max)(a.z, b.z) / signal_cell));
                for (long long gx = x0; gx <= x1; ++gx)
                    for (long long gz = z0; gz <= z1; ++gz) span_grid[cell_key(gx, gz)].push_back({ci, k});
            }
        }
        for (const auto& placement : placements) {
            if (!placement.is_signal()) continue;
            const auto key = trainz::kuid_key(placement.kuid);
            const auto model = model_paths.find(key);
            if (model == model_paths.end() || model->second.empty()) {
                conversion.report.placements_missing++;
                continue;
            }
            const glm::dvec3 pos{placement.east, placement.altitude, placement.north};
            const long long gx = static_cast<long long>(std::floor(pos.x / signal_cell));
            const long long gz = static_cast<long long>(std::floor(pos.z / signal_cell));
            struct Best {
                double distance = 1e30;
                std::size_t chain = 0, span = 0;
                double t = 0.0;
            } best;
            for (long long dx = -3; dx <= 3; ++dx)
                for (long long dz = -3; dz <= 3; ++dz) {
                    const auto found = span_grid.find(cell_key(gx + dx, gz + dz));
                    if (found == span_grid.end()) continue;
                    for (const auto& [ci, k] : found->second) {
                        const auto& span = chains[ci].spans[k];
                        const double vx = span.b.x - span.a.x, vz = span.b.z - span.a.z;
                        const double len2 = vx * vx + vz * vz;
                        if (len2 < 1e-12) continue;
                        const double t = std::clamp(((pos.x - span.a.x) * vx + (pos.z - span.a.z) * vz) / len2, 0.0, 1.0);
                        const double px = span.a.x + vx * t, pz = span.a.z + vz * t;
                        const double dist = std::hypot(pos.x - px, pos.z - pz);
                        if (dist < best.distance) best = {dist, ci, k, t};
                    }
                }
            if (best.distance > 250.0) {
                conversion.warn("track: signal #" + std::to_string(placement.uid) + " is not near a rail: left out");
                continue;
            }
            const auto& chain = chains[best.chain];
            const auto& span = chain.spans[best.span];
            const double chainage = span.sigma0 + best.t * (span.sigma1 - span.sigma0);
            const double px = span.a.x + (span.b.x - span.a.x) * best.t;
            const double pz = span.a.z + (span.b.z - span.a.z) * best.t;
            const double py = span.a.y + (span.b.y - span.a.y) * best.t;
            const glm::dvec2 spline_dir = span.spline_sign > 0 ? span.dir : -span.dir;
            const glm::dvec2 right{spline_dir.y, -spline_dir.x};
            const double side = (pos.x - px) * right.x + (pos.z - pz) * right.y;
            const double trackside = signal_info(placement.kuid).trackside;
            const double along_sign = (side * (trackside < -0.01 ? -1.0 : 1.0) >= 0.0) ? 1.0 : -1.0;
            const double travel_sign = along_sign * static_cast<double>(span.spline_sign);
            const bool reversed = travel_sign < 0.0;
            const glm::dvec2 facing{span.dir.x * travel_sign, span.dir.y * travel_sign};
            const double heading = std::atan2(facing.x, facing.y);
            const double facing_side = side * along_sign;
            auto& object = track_scene.create("signal #" + std::to_string(placement.uid));
            object.transform().position = pos;
            object.transform().rotation =
                glm::angleAxis(heading + signal_model_turn_degrees * track_degrees, glm::dvec3(0.0, 1.0, 0.0));
            object.add<scene::Model>().file.path = model->second;
            auto& signal = object.add<track::TrackSignal>();
            signal.sub_objects = 1;
            track::SignalHead head;
            head.sub_object = 0;
            head.type = types.at(key).first;
            signal.heads.push_back(std::move(head));
            auto& attachment = object.add<track::TrackAttachment>();
            attachment.track = reflect::ObjectRef{chain.object->id()};
            attachment.path = 0;
            attachment.distance = chainage;
            attachment.reversed = reversed;
            attachment.side = facing_side < 0.0 ? track::TrackSide::left : track::TrackSide::right;
            attachment.sideways = std::abs(side);
            attachment.height = pos.y - py;
            attachment.turn = signal_model_turn_degrees;
            ++signal_count;
            ++signal_heads;
        }
    }
    if (missing_vertices != 0) conversion.warn("track: " + std::to_string(missing_vertices) + " segments have missing vertices");
    if (loop_chains != 0)
        conversion.warn("track: " + std::to_string(loop_chains) + " closed loops have no junction");
    const auto file = conversion.scenes / "track.scene.json5";
    if (!write_bytes(file, scene::save_scene(track_scene)))
        conversion.warn(utf8(file) + ": cannot be written");
    const auto global = conversion.options.project / "GLOBAL" / "tsection.dat";
    std::error_code ec;
    if (!fs::exists(global, ec) &&
        !write_bytes(global, "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( 1\r\n\tTrackSection ( 1 SectionSize ( 1.5 500 ) )\r\n)\r\n"
                             "TrackShapes ( 0 )\r\n"))
        conversion.warn(utf8(global) + ": cannot be written");
    conversion.report.track_segments = edges.size();
    conversion.report.track_alignments = alignment_count;
    conversion.report.track_junctions = static_cast<std::size_t>(junction_count);
    conversion.report.signals = signal_count;
    conversion.report.signal_heads = signal_heads;
}

// Non-rail splines as ribbon models, one glTF per 2048 m tile carrying all
// road / wire / other kind-track strips in it; a tile scene object places it.
void convert_spline_ribbons(Conversion& conversion, const RouteTrackData& data,
                            std::map<std::pair<int, int>, std::string>& tile_models) {
    if (data.splines.empty()) return;
    struct Style {
        int id = 0;
        float width = 0.15f;
        bool vertical = false;
        bool double_ribbon = false;
        float red = 0.5f, green = 0.5f, blue = 0.5f;
    };
    struct MaterialData {
        std::string name;
        float diffuse[3]{0.5f, 0.5f, 0.5f};
        float emissive[3]{0.0f, 0.0f, 0.0f};
        float opacity = 1.0f;
        bool two_sided = true;
        bool alpha_mask = false;
        std::string texture;
    };
    struct ChunkData {
        MaterialData material;
        std::vector<float> positions, normals, uvs;
        std::vector<std::uint32_t> indices;
    };
    struct SplineAsset {
        bool loaded = false;
        bool usable = false;
        Style style;
        trainz::ImModel model;
        double y_min = 0.0, y_max = 1.0, mesh_length = 0.0;
        std::vector<const AssetView*> contexts;
        std::vector<MaterialData> materials;
        bool materials_ready = false;
    };

    std::deque<AssetView> view_storage;
    std::vector<std::pair<AssetLibrary::Location, const AssetView*>> loaded_views;
    const auto load_view = [&](const AssetLibrary::Location location) -> const AssetView* {
        for (const auto& [known, view] : loaded_views)
            if (known.cdp == location.cdp && known.index == location.index && known.tzarc == location.tzarc) return view;
        AssetView view;
        std::string error;
        if (!conversion.library.load_view(location, view, error)) return nullptr;
        view_storage.push_back(std::move(view));
        const AssetView* added = &view_storage.back();
        loaded_views.emplace_back(location, added);
        return added;
    };

    std::unordered_map<std::string, Style> style_cache;
    std::unordered_map<std::string, SplineAsset> assets;
    std::unordered_set<std::string> spline_textures;
    bool folder_ready = false;
    std::error_code ec;
    const auto folder = conversion.content / "Models" / "TrainzSplines";
    const auto ensure_folder = [&] {
        if (!folder_ready) {
            fs::create_directories(folder, ec);
            folder_ready = true;
        }
    };

    const auto copy_spline_texture = [&](SplineAsset& asset, const std::string& source, const std::string& key,
                                         std::string& out_name) -> bool {
        std::string image_name;
        std::string image_bytes;
        if (!read_trained_texture(conversion, asset.contexts, source, image_name, image_bytes)) return false;
        std::string name = "sp_" + sanitize_name(key) + "_" + lower(strip_ext(basename_of(image_name)));
        auto ext = extension_of(image_name);
        if (!is_image_extension(ext)) ext = ".png";
        name += ext;
        if (conversion.options.max_texture_size != 0) {
            if (const auto changed = downscale_texture(image_bytes, image_name, conversion.options.max_texture_size)) {
                name = "sp_" + sanitize_name(key) + "_" + changed->first;
                image_bytes = changed->second;
            }
        }
        {
            const auto check = assets::import_image(image_bytes, extension_of(name));
            if (!check.ok() || check.image.width == 0 || check.image.height == 0) return false;
        }
        if (spline_textures.insert(name).second) {
            ensure_folder();
            const auto file = folder / from_utf8(name);
            if (!write_bytes(file, image_bytes)) {
                conversion.warn(utf8(file) + ": cannot be written");
                return false;
            }
            if (conversion.options.max_texture_size != 0)
                write_bytes(folder / from_utf8(name + ".import.json5"),
                            texture_import_settings(conversion.options.max_texture_size));
            conversion.report.textures_copied++;
        }
        out_name = std::move(name);
        return true;
    };

    const auto prepare_materials = [&](SplineAsset& asset, const std::string& key) {
        if (asset.materials_ready) return;
        asset.materials_ready = true;
        asset.materials.resize(asset.model.chunks.size());
        for (std::size_t ci = 0; ci < asset.model.chunks.size(); ++ci) {
            const auto& chunk = asset.model.chunks[ci];
            MaterialData material;
            material.name = chunk.material.name.empty() ? "material_" + std::to_string(ci) : chunk.material.name;
            material.name = sanitize_name(key + "_" + material.name);
            for (int k = 0; k < 3; ++k) {
                material.diffuse[k] = std::clamp(chunk.material.diffuse[k], 0.0f, 1.0f);
                material.emissive[k] = std::clamp(chunk.material.emissive[k], 0.0f, 1.0f);
            }
            material.opacity = std::clamp(chunk.material.opacity, 0.0f, 1.0f);
            material.two_sided = true;
            material.alpha_mask = chunk.material.alpha_mask;
            std::string diffuse_source;
            for (const auto& slot : chunk.material.textures)
                if (slot.slot_type == 1 && diffuse_source.empty()) diffuse_source = slot.source;
            if (diffuse_source.empty()) {
                for (const auto& slot : chunk.material.textures) {
                    if (slot.slot_type == 6 || slot.slot_type == 2 || slot.slot_type == 3) {
                        diffuse_source = slot.source;
                        break;
                    }
                }
            }
            if (!diffuse_source.empty()) copy_spline_texture(asset, diffuse_source, key, material.texture);
            asset.materials[ci] = std::move(material);
        }
    };

    const auto get_asset = [&](const Kuid& kuid, const std::string& key) -> SplineAsset& {
        auto& asset = assets[key];
        if (asset.loaded) return asset;
        asset.loaded = true;
        std::string text, cls;
        const AssetView* self = nullptr;
        if (const auto location = conversion.library.locate(kuid)) {
            self = load_view(*location);
            if (self) {
                if (const auto* user = ChumpFile::find_tag(self->tags, "username")) text = lower(user->text);
                if (const auto* c = ChumpFile::find_tag(self->tags, "category-class")) cls = lower(c->text);
            }
        }
        Style style;
        if (text.find("invisible") != std::string::npos || text.find("невидим") != std::string::npos) {
            style.id = -1;
        } else if (kuid.user == 413547 || text.find("wire") != std::string::npos || text.find("lep") != std::string::npos ||
                   text.find("tros") != std::string::npos || text.find("contact") != std::string::npos || cls == "oc") {
            style.id = 1; style.width = 0.06f; style.vertical = true; style.red = 0.18f; style.green = 0.20f; style.blue = 0.22f;
        } else if (cls == "sf" || text.find("fence") != std::string::npos || text.find("забор") != std::string::npos) {
            style.id = 3; style.width = 1.5f; style.vertical = true; style.red = 0.38f; style.green = 0.37f; style.blue = 0.34f;
        } else if (cls == "sr" || text.find("road") != std::string::npos || text.find("asphalt") != std::string::npos ||
                   text.find("дорог") != std::string::npos) {
            style.id = 0; style.width = 6.0f; style.red = 0.22f; style.green = 0.22f; style.blue = 0.23f;
        } else if (cls == "sp" || text.find("platform") != std::string::npos) {
            style.id = 4; style.width = 4.0f; style.red = 0.45f; style.green = 0.44f; style.blue = 0.41f;
        } else {
            style.id = 2; style.width = 0.12f; style.double_ribbon = true; style.red = 0.35f; style.green = 0.33f; style.blue = 0.30f;
        }
        asset.style = style;
        if (style.id < 0 || !self) return asset;
        const auto meshes = mesh_entries(self->tags);
        if (meshes.empty()) return asset;
        const MeshEntry& entry = meshes.front();
        const AssetView* mesh_view = self;
        if (entry.mesh_asset && !(entry.mesh_asset->user == kuid.user && entry.mesh_asset->content == kuid.content)) {
            const auto location = conversion.library.locate(*entry.mesh_asset, "mesh");
            if (!location) return asset;
            mesh_view = load_view(*location);
            if (!mesh_view) return asset;
        }
        std::string mesh_name = entry.mesh;
        if (ends_with_ci(mesh_name, ".lm")) {
            const auto* ref = mesh_view->find(mesh_name + ".txt");
            std::string error;
            const auto text_lm = ref ? conversion.library.read(*mesh_view, *ref, error) : std::nullopt;
            if (!text_lm) return asset;
            const auto lods = parse_lm_descriptor(*text_lm);
            if (lods.empty()) return asset;
            mesh_name = lods.front().second;
        }
        const auto* ref = mesh_view->find(mesh_name);
        if (!ref) return asset;
        const auto ext = lower(extension_of(mesh_name));
        if (ext != ".im" && ext != ".trainzmesh" && ext != ".srt") return asset;
        std::string read_error;
        const auto bytes = conversion.library.read(*mesh_view, *ref, read_error);
        if (!bytes) return asset;
        trainz::ImModel model;
        if (ext == ".im") model = trainz::parse_im(*bytes);
        else if (ext == ".trainzmesh") model = trainz::parse_trainzmesh(*bytes);
        else model = trainz::parse_srt(*bytes);
        if (!model.ok()) return asset;
        double y_min = 1e30, y_max = -1e30;
        bool any = false;
        const float entry_scale = std::isfinite(entry.scale) && entry.scale > 0.01f ? entry.scale : 1.0f;
        for (const auto& chunk : model.chunks) {
            if (!chunk.triangles() || chunk.indices.size() < 3) continue;
            for (std::size_t v = 0; v + 2 < chunk.positions.size(); v += 3) {
                const float y = chunk.positions[v + 1] * entry_scale;
                if (!std::isfinite(y)) continue;
                y_min = (std::min)(y_min, static_cast<double>(y));
                y_max = (std::max)(y_max, static_cast<double>(y));
                any = true;
            }
        }
        if (!any || y_max - y_min < 0.01) return asset;
        if (entry_scale != 1.0f) {
            for (auto& chunk : model.chunks)
                for (float& value : chunk.positions) value *= entry_scale;
        }
        double mesh_length = y_max - y_min;
        if (const auto* track = ChumpFile::find_tag(self->tags, "track"); track && track->container()) {
            for (const auto& child : track->children) {
                if (child.name != "mesh-length") continue;
                double value = 0.0;
                if (child.type == trainz::TagType::float32) value = child.number;
                else if (child.type == trainz::TagType::int32) value = static_cast<double>(child.integer);
                if (value > 0.01) mesh_length = value * entry_scale;
                break;
            }
        }
        asset.model = std::move(model);
        asset.y_min = y_min;
        asset.y_max = y_max;
        asset.mesh_length = mesh_length > 0.01 ? mesh_length : (y_max - y_min);
        asset.contexts.push_back(mesh_view);
        if (mesh_view != self) asset.contexts.push_back(self);
        asset.usable = true;
        return asset;
    };

    std::map<std::pair<int, int>, std::map<std::string, ChunkData>> tiles;
    std::size_t used = 0;
    for (const auto& segment : data.splines) {
        const auto va = data.vertices.find(segment.first);
        const auto vb = data.vertices.find(segment.second);
        if (va == data.vertices.end() || vb == data.vertices.end() || segment.first == segment.second) continue;
        const glm::dvec3 p0 = world_of(va->second);
        const glm::dvec3 p1 = world_of(vb->second);
        const auto key = trainz::kuid_key(segment.kuid);
        SplineAsset& asset = get_asset(segment.kuid, key);
        const Style style = asset.style;
        if (style.id < 0) continue;
        const double mid_x = (p0.x + p1.x) * 0.5, mid_z = (p0.z + p1.z) * 0.5;
        const int tx = static_cast<int>(std::floor((mid_x + 1024.0) / 2048.0));
        const int tz = static_cast<int>(std::floor((mid_z + 1024.0) / 2048.0));
        const auto origin_x = static_cast<double>(tx) * 2048.0;
        const auto origin_z = static_cast<double>(tz) * 2048.0;
        if (asset.usable) {
            const std::vector<glm::dvec3> samples = sample_curve(segment, p0, p1, 0.02, 1.5, 256);
            if (samples.size() < 2) continue;
            std::vector<double> cum(samples.size(), 0.0);
            for (std::size_t i = 1; i < samples.size(); ++i)
                cum[i] = cum[i - 1] + std::hypot(samples[i].x - samples[i - 1].x, samples[i].z - samples[i - 1].z);
            const double total = cum.back();
            if (total < 0.05) continue;
            prepare_materials(asset, key);
            auto& chunks = tiles[{tx, tz}];
            const double span_y = asset.y_max - asset.y_min;
            const double mesh_length = asset.mesh_length > 0.01 ? asset.mesh_length : span_y;
            const int copies = (std::max)(1, static_cast<int>(std::llround(total / mesh_length)));
            const double tile_len = total / static_cast<double>(copies);
            for (std::size_t ci = 0; ci < asset.model.chunks.size(); ++ci) {
                const auto& src = asset.model.chunks[ci];
                if (!src.triangles() || src.indices.size() < 3) continue;
                const std::size_t vc = src.vertex_count();
                if (vc == 0 || src.positions.size() < vc * 3) continue;
                const std::string chunk_key = "a" + key + "_" + std::to_string(ci);
                auto& chunk = chunks[chunk_key];
                if (chunk.positions.empty() && chunk.indices.empty()) {
                    chunk.material = asset.materials[ci];
                }
                const bool has_normals = src.normals.size() >= vc * 3;
                const bool has_uvs = src.uvs.size() >= vc * 2;
                std::size_t cursor = 0;
                for (int copy = 0; copy < copies; ++copy) {
                    const std::size_t base_vertex = chunk.positions.size() / 3;
                    for (std::size_t v = 0; v < vc; ++v) {
                        const float mx = src.positions[v * 3];
                        const float my = src.positions[v * 3 + 1];
                        const float mz = src.positions[v * 3 + 2];
                        if (!std::isfinite(mx) || !std::isfinite(my) || !std::isfinite(mz)) {
                            chunk.positions.insert(chunk.positions.end(), {0.0f, 0.0f, 0.0f});
                            chunk.normals.insert(chunk.normals.end(), {0.0f, 0.0f, 0.0f});
                            chunk.uvs.insert(chunk.uvs.end(), {0.0f, 0.0f});
                            continue;
                        }
                        const double t = std::clamp((static_cast<double>(my) - asset.y_min) / span_y, 0.0, 1.0);
                        const double d = (static_cast<double>(copy) + t) * tile_len;
                        while (cursor + 1 < cum.size() && cum[cursor + 1] <= d) ++cursor;
                        std::size_t idx = cursor;
                        if (idx + 1 >= samples.size()) idx = samples.size() - 2;
                        const double seg_len = cum[idx + 1] - cum[idx];
                        const double u = seg_len > 1e-12 ? (d - cum[idx]) / seg_len : 0.0;
                        const glm::dvec3 p = samples[idx] + (samples[idx + 1] - samples[idx]) * u;
                        glm::dvec3 forward = samples[idx + 1] - samples[idx];
                        const double flen = glm::length(forward);
                        forward = flen > 1e-12 ? forward / flen : glm::dvec3(0.0, 0.0, 1.0);
                        glm::dvec3 right{forward.z, 0.0, -forward.x};
                        const double rlen = glm::length(right);
                        right = rlen > 1e-12 ? right / rlen : glm::dvec3(1.0, 0.0, 0.0);
                        glm::dvec3 up = glm::cross(forward, right);
                        const double ulen = glm::length(up);
                        up = ulen > 1e-12 ? up / ulen : glm::dvec3(0.0, 1.0, 0.0);
                        const glm::dvec3 q = p + right * static_cast<double>(mx) + up * static_cast<double>(mz);
                        const float local_north = static_cast<float>(q.z - origin_z);
                        const float local_east = static_cast<float>(q.x - origin_x);
                        const float local_up = static_cast<float>(q.y);
                        chunk.positions.insert(chunk.positions.end(), {-local_north, local_east, local_up});
                        glm::dvec3 normal = up;
                        if (has_normals) {
                            const double nx = src.normals[v * 3], ny = src.normals[v * 3 + 1], nz = src.normals[v * 3 + 2];
                            if (std::isfinite(nx) && std::isfinite(ny) && std::isfinite(nz)) {
                                glm::dvec3 n = right * nx + forward * ny + up * nz;
                                const double nl = glm::length(n);
                                if (nl > 1e-9) normal = n / nl;
                            }
                        }
                        chunk.normals.insert(chunk.normals.end(), {static_cast<float>(-normal.z), static_cast<float>(normal.x),
                                                                   static_cast<float>(normal.y)});
                        if (has_uvs)
                            chunk.uvs.insert(chunk.uvs.end(), {src.uvs[v * 2], src.uvs[v * 2 + 1]});
                        else
                            chunk.uvs.insert(chunk.uvs.end(), {0.0f, 0.0f});
                    }
                    for (std::size_t t = 0; t + 2 < src.indices.size(); t += 3) {
                        const std::uint32_t i0 = src.indices[t] < vc ? src.indices[t] : 0;
                        const std::uint32_t i1 = src.indices[t + 1] < vc ? src.indices[t + 1] : 0;
                        const std::uint32_t i2 = src.indices[t + 2] < vc ? src.indices[t + 2] : 0;
                        chunk.indices.insert(chunk.indices.end(),
                                             {static_cast<std::uint32_t>(base_vertex + i0), static_cast<std::uint32_t>(base_vertex + i1),
                                              static_cast<std::uint32_t>(base_vertex + i2)});
                    }
                }
            }
            ++used;
            continue;
        }
        const bool wide = style.id == 0 || style.id == 4;
        std::vector<glm::dvec3> samples =
            wide ? sample_curve(segment, p0, p1, 0.03, 4.0, 32) : sample_curve(segment, p0, p1, 0.08, 8.0, 16);
        if (samples.size() < 2) continue;
        auto& chunks = tiles[{tx, tz}];
        auto& chunk = chunks[std::to_string(style.id)];
        if (chunk.positions.empty()) {
            chunk.material.name = "trainz_spline_" + std::to_string(style.id);
            chunk.material.diffuse[0] = style.red;
            chunk.material.diffuse[1] = style.green;
            chunk.material.diffuse[2] = style.blue;
            chunk.material.opacity = 1.0f;
            chunk.material.two_sided = true;
        }
        const auto add_ribbon = [&](const bool vertical) {
            const std::size_t base_vertex = chunk.positions.size() / 3;
            const std::size_t n = samples.size();
            const bool ground_based = vertical && style.id == 3;
            double along = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                if (i > 0) along += glm::length(glm::dvec2(samples[i].x - samples[i - 1].x, samples[i].z - samples[i - 1].z));
                glm::dvec3 tangent;
                if (i == 0) tangent = samples[1] - samples[0];
                else if (i + 1 == n) tangent = samples[n - 1] - samples[n - 2];
                else tangent = samples[i + 1] - samples[i - 1];
                tangent.y = 0.0;
                const double len = std::sqrt(tangent.x * tangent.x + tangent.z * tangent.z);
                glm::dvec3 side{0.0, 0.0, 0.0};
                if (len > 1e-9) side = {-tangent.z / len, 0.0, tangent.x / len};
                glm::dvec3 offset_a, offset_b;
                if (vertical) {
                    offset_a = {0.0, -style.width * 0.5, 0.0};
                    offset_b = {0.0, style.width * 0.5, 0.0};
                } else {
                    offset_a = side * (style.width * 0.5);
                    offset_b = -offset_a;
                }
                glm::dvec3 center = samples[i];
                if (!vertical) center += glm::dvec3(0.0, 0.03, 0.0);
                else if (ground_based) center += glm::dvec3(0.0, style.width * 0.5, 0.0);
                const glm::dvec3 a = center + offset_a;
                const glm::dvec3 b = center + offset_b;
                // In IM input axes normals are (-north, east, up).
                const float n0 = vertical ? static_cast<float>(-side.z) : 0.0f;
                const float n1 = vertical ? static_cast<float>(side.x) : 0.0f;
                const float n2 = vertical ? static_cast<float>(side.y) : 1.0f;
                for (const auto& q : {a, b}) {
                    // IM axes (x south, y east, z up) -> openRTS (east, up, north).
                    const float local_north = static_cast<float>(q.z - origin_z);
                    const float local_east = static_cast<float>(q.x - origin_x);
                    const float local_up = static_cast<float>(q.y);
                    chunk.positions.push_back(-local_north);
                    chunk.positions.push_back(local_east);
                    chunk.positions.push_back(local_up);
                    chunk.normals.push_back(n0);
                    chunk.normals.push_back(n1);
                    chunk.normals.push_back(n2);
                }
                const float v = static_cast<float>(along);
                chunk.uvs.insert(chunk.uvs.end(), {0.0f, v, 1.0f, v});
                if (i + 1 < n) {
                    const std::uint32_t a0 = static_cast<std::uint32_t>(base_vertex + (i * 2));
                    const std::uint32_t b0 = a0 + 1;
                    const std::uint32_t a1 = a0 + 2;
                    const std::uint32_t b1 = a0 + 3;
                    chunk.indices.insert(chunk.indices.end(), {a0, a1, b0, b0, a1, b1});
                }
            }
        };
        if (style.double_ribbon) {
            add_ribbon(false);
            add_ribbon(true);
        } else {
            add_ribbon(style.vertical);
        }
        ++used;
    }
    if (used == 0) return;
    ensure_folder();
    std::size_t models = 0;
    for (auto& [tile, chunks] : tiles) {
        trainz::ImModel model;
        for (auto& [id, chunk] : chunks) {
            (void)id;
            if (chunk.positions.empty() || chunk.indices.empty()) continue;
            trainz::ImChunk im;
            im.material.name = chunk.material.name.empty() ? "trainz_spline" : chunk.material.name;
            for (int k = 0; k < 3; ++k) {
                im.material.diffuse[k] = chunk.material.diffuse[k];
                im.material.emissive[k] = chunk.material.emissive[k];
            }
            im.material.two_sided = chunk.material.two_sided;
            im.material.opacity = chunk.material.opacity;
            im.material.alpha_mask = chunk.material.alpha_mask;
            if (!chunk.material.texture.empty()) {
                trainz::ImTextureSlot slot;
                slot.slot_type = 1;
                slot.source = chunk.material.texture;
                slot.amount = 1.0f;
                im.material.textures.push_back(std::move(slot));
            }
            im.primitive_flags = 4;
            im.positions = std::move(chunk.positions);
            im.normals = std::move(chunk.normals);
            im.uvs = std::move(chunk.uvs);
            im.indices = std::move(chunk.indices);
            model.chunks.push_back(std::move(im));
        }
        if (model.chunks.empty()) continue;
        std::vector<trainz::GltfImPart> parts;
        trainz::GltfImPart part;
        part.model = &model;
        part.lod = 0;
        part.name = "splines";
        parts.push_back(part);
        const auto written = trainz::write_im_gltf(parts, [&](const std::string_view source, const std::uint32_t) -> std::string {
            const std::string name(source);
            return spline_textures.contains(name) ? name : std::string{};
        });
        if (written.json.empty()) continue;
        const std::string name = "tile_" + std::to_string(tile.first) + "_" + std::to_string(tile.second) + ".gltf";
        if (!write_bytes(folder / from_utf8(name), written.json)) continue;
        tile_models[tile] = "Models/TrainzSplines/" + name;
        ++models;
    }
    conversion.report.spline_models = models;
    conversion.report.spline_chains = tiles.size();
}
} // namespace


Report convert(const Options& options) {
    Report report;
    if (options.route_cdps.empty()) {
        report.error = "no route CDP given";
        return report;
    }
    if (options.project.empty()) {
        report.error = "no project folder given";
        return report;
    }
    Conversion conversion{options, report, {}, {}, {}, {}, {}, {}};
    std::string error;
    const std::size_t route_cdp_count = options.route_cdps.size();
    for (const auto& path : options.route_cdps) {
        if (!conversion.library.add_cdp(path, error)) {
            report.error = utf8(path) + ": " + error;
            return report;
        }
    }
    for (const auto& path : options.content_cdps) {
        if (!conversion.library.add_cdp(path, error)) {
            report.error = utf8(path) + ": " + error;
            return report;
        }
    }
    for (const auto& path : options.tzarcs) {
        if (!conversion.library.add_tzarc(path, error)) {
            report.error = utf8(path) + ": " + error;
            return report;
        }
    }
    report.assets_indexed = conversion.library.asset_count();

    // The route asset: the first map asset in the route CDPs.
    std::optional<AssetLibrary::Location> route_location;
    for (std::size_t cdp_index = 0; cdp_index < route_cdp_count && !route_location; ++cdp_index) {
        const auto& cdp = conversion.library.cdp(cdp_index);
        for (std::size_t i = 0; i < cdp.assets().size(); ++i) {
            if (cdp.assets()[i].kind == "map") {
                route_location = AssetLibrary::Location{cdp_index, i};
                break;
            }
        }
    }
    if (!route_location) {
        report.error = "no route (kind map) asset in the route CDP";
        return report;
    }
    AssetView route;
    if (!conversion.library.load_view(*route_location, route, error)) {
        report.error = "route asset tags: " + error;
        return report;
    }
    const std::string route_username = !route.info.username.empty() ? route.info.username
                                      : (!route.info.username_ru.empty() ? route.info.username_ru : route.info.container_name);
    const std::string route_name = options.name.empty() ? route_username : options.name;
    const std::string id = options.id.empty() ? sanitize_name(route_name) + "_openrts" : options.id;

    std::map<std::pair<int, int>, BoardData> boards;
    std::vector<RoutePlacement> placements;
    RouteTrackData track_data;
    ServiceData service;
    std::unordered_map<std::string, Kuid> scenery_kuids;
    std::set<std::pair<int, int>> tile_keys;
    std::size_t progress_total = route.files.size();
    std::size_t progress_done = 0;
    for (const auto& file : route.files) {
        ++progress_done;
        if (options.progress && (progress_done % 50 == 0 || progress_done == progress_total)) options.progress(progress_done, progress_total);
        const auto name = lower(basename_of(file.path));
        if (name.ends_with(".gnd")) {
            const auto coords = parse_mapfile_coords(name, ".gnd");
            if (!coords) continue;
            std::string read_error;
            const auto bytes = conversion.library.read(route, file, read_error);
            if (!bytes) {
                report.route_board_failed++;
                conversion.warn(name + ": " + read_error);
                continue;
            }
            auto parsed = trainz::parse_gnd(*bytes);
            if (!parsed.board.ok) {
                report.route_board_failed++;
                conversion.warn(name + ": " + parsed.error);
                continue;
            }
            BoardData board;
            board.bx = coords->first;
            board.by = coords->second;
            board.gnd = std::move(parsed.board);
            boards[{board.bx, board.by}] = std::move(board);
            report.route_boards++;
            // Terrain tiles this board touches.
            const double east_low = coords->second * board_size;
            const double east_high = east_low + board_size;
            const double north_low = -(coords->first * board_size + board_size);
            const double north_high = north_low + board_size;
            const int tx0 = static_cast<int>(std::floor((east_low + 1024.0) / tile_size));
            const int tx1 = static_cast<int>(std::floor((east_high - 1e-6 + 1024.0) / tile_size));
            const int tz0 = static_cast<int>(std::floor((north_low + 1024.0) / tile_size));
            const int tz1 = static_cast<int>(std::floor((north_high - 1e-6 + 1024.0) / tile_size));
            for (int tx = tx0; tx <= tx1; ++tx)
                for (int tz = tz0; tz <= tz1; ++tz) tile_keys.insert({tx, tz});
        } else if (name.ends_with(".obs")) {
            const auto coords = parse_mapfile_coords(name, ".obs");
            if (!coords) continue;
            std::string read_error;
            const auto bytes = conversion.library.read(route, file, read_error);
            if (!bytes) {
                conversion.warn(name + ": " + read_error);
                continue;
            }
            const auto parsed = trainz::parse_obs(*bytes);
            for (const auto& object : parsed.objects) {
                (void)coords;
                RoutePlacement placement;
                placement.kuid = object.kuid;
                placement.uid = object.uid;
                placement.tag = object.tag;
                placement.east = static_cast<double>(object.board_y) * board_size + static_cast<double>(object.y);
                placement.north = -(static_cast<double>(object.board_x) * board_size + static_cast<double>(object.x));
                placement.altitude = static_cast<double>(object.z);
                placement.rotation = object.rotation;
                placements.push_back(placement);
                const auto key = trainz::kuid_key(object.kuid);
                scenery_kuids.emplace(key, object.kuid);
            }
        } else if (name.ends_with(".trk")) {
            if (!parse_mapfile_coords(name, ".trk")) continue;
            std::string read_error;
            const auto bytes = conversion.library.read(route, file, read_error);
            if (!bytes) {
                conversion.warn(name + ": " + read_error);
                continue;
            }
            const auto parsed = trainz::parse_trk_file(*bytes);
            if (!parsed.error.empty()) {
                conversion.warn(name + ": " + parsed.error);
                continue;
            }
            for (const auto& segment : parsed.segments) {
                RouteTrackSegment converted;
                converted.first = segment.first_vertex;
                converted.second = segment.second_vertex;
                converted.kuid = segment.kuid;
                converted.flags = segment.flags;
                converted.length = segment.length;
                converted.tangent_first = segment.tangent_first;
                converted.tangent_second = segment.tangent_second;
                converted.has_tangents = segment.has_tangents;
                if (segment.rail()) track_data.rail.push_back(converted);
                else track_data.splines.push_back(converted);
            }
        } else if (name.ends_with(".vtx")) {
            if (!parse_mapfile_coords(name, ".vtx")) continue;
            std::string read_error;
            const auto bytes = conversion.library.read(route, file, read_error);
            if (!bytes) {
                conversion.warn(name + ": " + read_error);
                continue;
            }
            const auto parsed = trainz::parse_vtx_file(*bytes);
            if (!parsed.error.empty()) {
                conversion.warn(name + ": " + parsed.error);
                continue;
            }
            for (const auto& vertex : parsed.vertices) {
                RouteTrackVertex world;
                world.east = static_cast<double>(vertex.board_y) * board_size + static_cast<double>(vertex.y);
                world.north = -(static_cast<double>(vertex.board_x) * board_size + static_cast<double>(vertex.x));
                world.altitude = static_cast<double>(vertex.z);
                track_data.vertices[vertex.id] = world;
            }
        } else if (name.ends_with(".lyr") || name.ends_with(".bmk") || name.ends_with(".bmr") ||
                   name.ends_with(".rlr") || name.ends_with(".trc")) {
            if (name.starts_with("_temp_")) continue;
            std::string read_error;
            const auto bytes = conversion.library.read(route, file, read_error);
            if (!bytes) {
                conversion.warn(name + ": " + read_error);
                continue;
            }
            if (name.ends_with(".lyr")) {
                const auto parsed = trainz::parse_lyr_file(*bytes);
                if (!parsed.error.empty()) conversion.warn(name + ": " + parsed.error);
                else if (!parsed.layers.empty()) service.layers.push_back(parsed.layers);
            } else if (name.ends_with(".bmk") || name.ends_with(".bmr")) {
                const auto parsed = trainz::parse_bmk_file(*bytes);
                if (!parsed.error.empty()) conversion.warn(name + ": " + parsed.error);
                else service.bookmarks.insert(service.bookmarks.end(), parsed.bookmarks.begin(), parsed.bookmarks.end());
            } else if (name.ends_with(".rlr")) {
                if (name.find("index") != std::string::npos) {
                    const auto parsed = trainz::parse_rlr_index(*bytes);
                    if (!parsed.error.empty()) conversion.warn(name + ": " + parsed.error);
                } else {
                    const auto parsed = trainz::parse_rlr_file(*bytes);
                    if (!parsed.error.empty()) conversion.warn(name + ": " + parsed.error);
                    else service.rulers.insert(service.rulers.end(), parsed.rulers.begin(), parsed.rulers.end());
                }
            } else {
                const auto parsed = trainz::parse_trc_file(*bytes);
                if (!parsed.error.empty()) conversion.warn(name + ": " + parsed.error);
                else service.vehicles.insert(service.vehicles.end(), parsed.vehicles.begin(), parsed.vehicles.end());
            }
        }
    }
    report.placements = placements.size();
    report.spline_segments = track_data.splines.size();
    for (const auto& layer_list : service.layers) report.service_layers += layer_list.size();
    report.service_bookmarks = service.bookmarks.size();
    report.service_rulers = service.rulers.size();
    report.service_vehicles = service.vehicles.size();

    std::string project_error;
    auto made = project::create_project(options.project, route_name, id, project_error);
    if (!made) {
        report.error = project_error;
        return report;
    }
    made->converted_from = "Trainz/" + route_username;
    conversion.content = made->content();
    conversion.scenes = made->scenes();
    conversion.terrain = made->terrain();
    conversion.default_ground_material = make_default_ground(conversion);

    // Ground texture layers, one openRTS material per ground texture KUID.
    std::vector<GroundEntry> grounds;
    grounds.push_back({"__default", conversion.default_ground_material});
    std::unordered_map<std::string, std::uint16_t> ground_ids;
    ground_ids.emplace("__default", 0);
    if (options.terrain) {
        for (auto& [board_key, board] : boards) {
            (void)board_key;
            board.slot_ground.assign(board.gnd.layers.size(), 0);
            std::vector<char> used(board.gnd.layers.size(), 0);
            for (const auto slot : board.gnd.cell_layer)
                if (static_cast<std::size_t>(slot) < used.size()) used[static_cast<std::size_t>(slot)] = 1;
            for (const auto slot : board.gnd.cell_second)
                if (slot != 255 && static_cast<std::size_t>(slot) < used.size()) used[static_cast<std::size_t>(slot)] = 1;
            for (std::size_t slot = 0; slot < board.gnd.layers.size(); ++slot) {
                if (!board.gnd.layers[slot].valid || !used[slot]) continue;
                const auto& kuid = board.gnd.layers[slot].kuid;
                const auto ground_key = trainz::kuid_key(kuid);
                auto it = ground_ids.find(ground_key);
                if (it == ground_ids.end()) {
                    auto entry = convert_ground(conversion, kuid, ground_key);
                    if (entry.material_path == conversion.default_ground_material) {
                        it = ground_ids.emplace(ground_key, std::uint16_t{0}).first;
                    } else if (grounds.size() < 65535) {
                        const auto new_id = static_cast<std::uint16_t>(grounds.size());
                        grounds.push_back(entry);
                        it = ground_ids.emplace(ground_key, new_id).first;
                    } else {
                        continue;
                    }
                }
                board.slot_ground[slot] = it->second;
            }
        }
    }

    BoardLookup lookup;
    for (auto& [board_key, board] : boards) {
        (void)board_key;
        lookup.map.emplace(BoardLookup::key(board.bx, board.by), &board);
    }

    if (options.terrain && !boards.empty()) {
        std::vector<const BoardData*> all_boards;
        all_boards.reserve(boards.size());
        for (auto& [board_key, board] : boards) {
            (void)board_key;
            all_boards.push_back(&board);
        }
        std::vector<std::pair<int, int>> keys(tile_keys.begin(), tile_keys.end());
        std::size_t done = 0;
        for (const auto& [tx, tz] : keys) {
            const double east_low = static_cast<double>(tx) * tile_size - 1024.0 - board_size;
            const double east_high = static_cast<double>(tx) * tile_size + 1024.0 + board_size;
            const double north_low = static_cast<double>(tz) * tile_size - 1024.0 - board_size;
            const double north_high = static_cast<double>(tz) * tile_size + 1024.0 + board_size;
            std::vector<const BoardData*> candidates;
            for (const auto* board : all_boards) {
                const double be0 = board->by * board_size;
                const double be1 = be0 + board_size;
                const double bn0 = -(board->bx * board_size + board_size);
                const double bn1 = bn0 + board_size;
                if (be1 < east_low || be0 > east_high || bn1 < north_low || bn0 > north_high) continue;
                candidates.push_back(board);
            }
            if (candidates.empty()) candidates = all_boards;
            if (make_terrain_tile(conversion, tx, tz, lookup, candidates, grounds)) report.terrain_tiles++;
            else conversion.warn("terrain tile " + tile_name(tx, tz) + " could not be written");
            ++done;
            if (options.progress && (done % 10 == 0 || done == keys.size())) options.progress(done, keys.size());
        }
    }

    // Scenery models (one glTF model per placed KUID).
    std::unordered_map<std::string, std::string> model_paths;
    std::unordered_map<std::string, ModelConversion> model_meta;
    std::unordered_set<std::string> nonrenderable_kuids;
    if (options.scenery) {
        for (const auto& [key, kuid] : scenery_kuids) {
            const auto location = conversion.library.locate(kuid);
            if (!location) {
                model_paths.emplace(key, std::string{});
                report.models_failed++;
                conversion.warn("scenery asset " + trainz::kuid_text(kuid) + " is not in the content archives");
                continue;
            }
            {
                AssetView view;
                std::string view_error;
                if (conversion.library.load_view(*location, view, view_error)) {
                    const auto* kind = ChumpFile::find_tag(view.tags, "kind");
                    if (kind && lower(kind->text) == "mojunction" && !ChumpFile::find_tag(view.tags, "mesh-table") &&
                        !ChumpFile::find_tag(view.tags, "mesh")) {
                        // Invisible junction levers stand on the track; the
                        // track network carries their junctions.
                        nonrenderable_kuids.insert(key);
                        continue;
                    }
                }
            }
            auto converted = convert_model(conversion, *location, kuid);
            if (converted.path.empty()) {
                report.models_failed++;
                conversion.warn(trainz::kuid_text(kuid) + ": " + converted.warning);
                model_paths.emplace(key, std::string{});
            } else {
                report.models_converted++;
                model_meta.emplace(key, converted);
                model_paths.emplace(key, std::move(converted.path));
            }
        }
    }
    std::map<std::pair<int, int>, std::string> spline_tile_models;
    if (options.scenery) convert_spline_ribbons(conversion, track_data, spline_tile_models);

    if (options.scenery && (!placements.empty() || !spline_tile_models.empty())) {
        std::map<std::pair<int, int>, std::vector<const RoutePlacement*>> by_tile;
        for (const auto& placement : placements) {
            if (placement.is_signal()) continue; // in the track scene as a TrackSignal
            const auto key = trainz::kuid_key(placement.kuid);
            if (nonrenderable_kuids.contains(key)) continue;
            const auto found = model_paths.find(key);
            if (found == model_paths.end() || found->second.empty()) {
                report.placements_missing++;
                continue;
            }
            const int tx = static_cast<int>(std::floor((placement.east + 1024.0) / tile_size));
            const int tz = static_cast<int>(std::floor((placement.north + 1024.0) / tile_size));
            by_tile[{tx, tz}].push_back(&placement);
        }
        std::set<std::pair<int, int>> tile_keys_scene;
        for (const auto& [key, list] : by_tile) {
            (void)list;
            tile_keys_scene.insert(key);
        }
        for (const auto& [key, path] : spline_tile_models) {
            (void)path;
            tile_keys_scene.insert(key);
        }
        std::pair<int, int> start_tile{0, 0};
        std::size_t start_count = 0;
        for (const auto& key : tile_keys_scene) {
            const auto found_list = by_tile.find(key);
            const std::vector<const RoutePlacement*> empty;
            const auto& list = found_list == by_tile.end() ? empty : found_list->second;
            if (list.size() > start_count) {
                start_count = list.size();
                start_tile = key;
            }
            const int tx = key.first, tz = key.second;
            scene::Scene scene;
            scene.reserve(list.size() + 1);
            for (const auto* placement : list) {
                const auto model = model_paths.at(trainz::kuid_key(placement->kuid));
                const auto east = placement->east;
                const auto north = placement->north;
                const double local_x = east - static_cast<double>(tx) * tile_size;
                const double local_z = north - static_cast<double>(tz) * tile_size;
                auto& object = scene.create("scenery #" + std::to_string(placement->uid));
                object.transform().position = glm::dvec3(local_x, placement->altitude, local_z);
                object.transform().rotation = glm::angleAxis(glm::radians(-placement->rotation), glm::vec3(0.0f, 1.0f, 0.0f));
                auto& link = object.add<scene::MstsLink>();
                link.tile_x = tx;
                link.tile_z = tz;
                link.uid = placement->uid;
                object.add<scene::Model>().file.path = model;
                auto& msts = object.add<assets::MstsObject>();
                msts.kind = formats::WorldObjectKind::static_object;
            }
            if (const auto splines = spline_tile_models.find(key); splines != spline_tile_models.end()) {
                auto& object = scene.create("trainz splines");
                object.add<scene::Model>().file.path = splines->second;
                auto& msts = object.add<assets::MstsObject>();
                msts.kind = formats::WorldObjectKind::static_object;
            }
            const auto file = conversion.scenes / "tiles" / from_utf8(tile_name(tx, tz) + ".scene.json5");
            if (!write_bytes(file, scene::save_scene(scene))) {
                conversion.warn(utf8(file) + ": cannot be written");
                continue;
            }
            report.scene_tiles++;
            report.scene_objects += list.size() + (spline_tile_models.contains(key) ? 1u : 0u);
        }
        if (start_count > 0) {
            made->start_tile_x = start_tile.first;
            made->start_tile_z = start_tile.second;
        } else if (!tile_keys_scene.empty()) {
            made->start_tile_x = tile_keys_scene.begin()->first;
            made->start_tile_z = tile_keys_scene.begin()->second;
        }
    } else if (!boards.empty()) {
        const auto& board = boards.begin()->second;
        const double east = static_cast<double>(board.by) * board_size + board_size * 0.5;
        const double north = -(static_cast<double>(board.bx) * board_size + board_size * 0.5);
        made->start_tile_x = static_cast<int>(std::floor((east + 1024.0) / tile_size));
        made->start_tile_z = static_cast<int>(std::floor((north + 1024.0) / tile_size));
    }
    convert_track_scene(conversion, track_data, placements, model_paths, model_meta);
    if (!service.layers.empty() || !service.bookmarks.empty() || !service.rulers.empty() || !service.vehicles.empty()) {
        std::ostringstream sx;
        sx << "{\n    layers: [\n";
        for (const auto& list : service.layers) {
            for (const auto& layer : list)
                sx << "        { name: \"" << json_escape(layer.name) << "\", flags: " << static_cast<unsigned>(layer.flags) << " },\n";
        }
        sx << "    ],\n    bookmarks: [\n";
        for (const auto& b : service.bookmarks)
            sx << "        { board: [" << b.board_x << ", " << b.board_y << "], position: [" << b.x << ", " << b.y << ", " << b.z
               << "], angles: [" << b.angles[0] << ", " << b.angles[1] << ", " << b.angles[2] << "] },\n";
        sx << "    ],\n    rulers: [\n";
        for (const auto& r : service.rulers)
            sx << "        { start: [" << r.start[0] << ", " << r.start[1] << ", " << r.start[2] << "], end: [" << r.end[0] << ", "
               << r.end[1] << ", " << r.end[2] << "] },\n";
        sx << "    ],\n    vehicles: [\n";
        for (const auto& v : service.vehicles)
            sx << "        { name: \"" << json_escape(v.name) << "\", running_number: \"" << json_escape(v.running_number) << "\" },\n";
        sx << "    ],\n}\n";
        write_bytes(conversion.content / "trainz_service.json5", sx.str());
    }
    made->name = route_name;
    if (!project::write_route_scene(*made, project_error)) {
        report.error = project_error;
        return report;
    }
    if (!project::save_project(*made, project_error)) {
        report.error = project_error;
        return report;
    }
    return report;
}

} // namespace openrts::trainz_convert
