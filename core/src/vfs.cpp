// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/vfs.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <openrts/core/zip_archive.hpp>

#include <openrts/core/directory_watcher.hpp>

#ifdef _WIN32
#include <share.h>
#endif

namespace openrts::core {
namespace fs = std::filesystem;

const char* to_string(const VfsLayer layer) noexcept {
    switch (layer) {
    case VfsLayer::base_pack: return "base";
    case VfsLayer::folder: return "folder";
    case VfsLayer::patch_pack: return "patch";
    case VfsLayer::mod: return "mod";
    }
    return "unknown";
}

namespace {

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

[[nodiscard]] std::int64_t file_time(const fs::file_time_type time) {
    return static_cast<std::int64_t>(time.time_since_epoch().count());
}

struct FileStat {
    std::uint64_t size{};
    std::int64_t mtime{};
    friend bool operator==(const FileStat&, const FileStat&) = default;
};

[[nodiscard]] std::optional<FileStat> stat_file(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error) || error) return std::nullopt;
    const auto size = fs::file_size(path, error);
    if (error) return std::nullopt;
    const auto time = fs::last_write_time(path, error);
    if (error) return std::nullopt;
    return FileStat{size, file_time(time)};
}

// A file's bytes, read at once by its size. Byte by byte (a stream's
// iterators) it was over a third of the loading threads' work (2026-12-25).
[[nodiscard]] std::optional<std::string> read_whole_file(const fs::path& path) {
#ifdef _WIN32
    std::FILE* const opened = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
#else
    std::FILE* const opened = std::fopen(path.c_str(), "rb");
#endif
    if (!opened) return std::nullopt;
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(opened, &std::fclose);
    std::string bytes;
#ifdef _WIN32
    const auto size = _fseeki64(opened, 0, SEEK_END) == 0 ? _ftelli64(opened) : 0;
#else
    const auto size = std::fseek(opened, 0, SEEK_END) == 0 ? std::ftell(opened) : 0;
#endif
    std::rewind(opened);
    if (size > 0) {
        bytes.resize(static_cast<std::size_t>(size));
        bytes.resize(std::fread(bytes.data(), 1, bytes.size(), opened));
    }
    // What was written to it meanwhile, or a file that does not tell its size.
    char rest[4096];
    while (const auto got = std::fread(rest, 1, sizeof(rest), opened)) bytes.append(rest, got);
    return bytes;
}

// The paths of a source's files, side by side in blocks: a quarter of a
// million files, each with strings of its own, held 180 MB (2026-12-25).
// Only added to: what is kept stays where it is as long as a copy of the
// source has the blocks.
class Texts {
public:
    [[nodiscard]] std::string_view keep(const std::string_view text) {
        if (text.empty()) return {};
        if (text.size() > left_) {
            left_ = (std::max)(block_size, text.size());
            blocks_.push_back(std::make_unique_for_overwrite<char[]>(left_));
            at_ = blocks_.back().get();
        }
        std::memcpy(at_, text.data(), text.size());
        const std::string_view kept(at_, text.size());
        at_ += text.size();
        left_ -= text.size();
        return kept;
    }

private:
    static constexpr std::size_t block_size = 64 * 1024;

    std::vector<std::unique_ptr<char[]>> blocks_;
    char* at_ = nullptr;
    std::size_t left_ = 0;
};

// One file provided by a source; its texts are in the source's Texts.
struct SourceFile {
    std::string_view path{};     // virtual path, as spelled
    std::string_view location{}; // folder: path below the source root; archive: member name
    std::uint64_t size{};
    std::int64_t mtime{};    // folder files
    std::uint32_t crc{};     // archive members
    std::uint32_t zip_index{};

    [[nodiscard]] bool same_content(const SourceFile& other) const noexcept {
        return size == other.size && mtime == other.mtime && crc == other.crc;
    }
};

using FileTable = std::unordered_map<std::string_view, SourceFile>; // key -> file

// Immutable snapshot of one mounted folder or archive. A rescan or remount
// creates a new Source; readers holding an index keep the old one alive.
struct Source {
    std::size_t mount_id{};
    std::string name;
    VfsLayer layer{};
    int priority{};
    std::uint64_t order{};
    bool archive = false;
    fs::path location;
    VirtualPath mount_point;
    std::shared_ptr<Texts> texts = std::make_shared<Texts>(); // a copy (update_folder) adds to the same
    FileTable files;
    std::optional<ZipReader> zip;
    FileStat archive_stat;
    std::string error;

    void add(const std::string_view key, const std::string_view path, const std::string_view place, SourceFile file) {
        file.path = texts->keep(path);
        // Mostly the end of the virtual path.
        file.location = file.path.ends_with(place) ? file.path.substr(file.path.size() - place.size()) : texts->keep(place);
        files.insert_or_assign(key == file.path ? file.path : texts->keep(key), file);
    }

    [[nodiscard]] std::optional<std::string> read(const SourceFile& file, std::string& error_text) const {
        if (archive) {
            if (!zip || file.zip_index >= zip->entries().size()) {
                error_text = "Archive entry unavailable.";
                return std::nullopt;
            }
            return zip->read(zip->entries()[file.zip_index], error_text);
        }
        auto bytes = read_whole_file(location / fs::path(std::u8string(file.location.begin(), file.location.end())));
        if (!bytes) error_text = "Cannot open " + name + "/" + std::string(file.location);
        return bytes;
    }
};

[[nodiscard]] bool higher_priority(const Source& a, const Source& b) {
    if (a.layer != b.layer) return a.layer > b.layer;
    if (a.priority != b.priority) return a.priority > b.priority;
    return a.order > b.order;
}

// A folder source's files as the content names them. The folder's part is
// worked out once for all the files of a folder.
class FileNames {
public:
    FileNames(const VirtualPath& mount_point, const fs::path& root) : mount_point_(mount_point), root_(root.native()) {}

    std::string path, key, location; // of the file taken last (SourceFile)

    // `file` is below the root; false: the content cannot name it.
    [[nodiscard]] bool take(const fs::path& file) {
        Text text(file.native());
        text.remove_prefix((std::min)(root_.size(), text.size()));
        if (!text.empty() && separator(text.front())) text.remove_prefix(1);
        std::size_t at = text.size();
        while (at > 0 && !separator(text[at - 1])) --at;
        const auto folder = text.substr(0, at); // with its separator
        const auto name = text.substr(at);
        // A name of plain letters goes after its folder's; any other by the
        // rules for a whole path.
        const bool plain = std::all_of(name.begin(), name.end(), [](const Letter c) {
            return static_cast<std::make_unsigned_t<Letter>>(c) < 0x80 && c != '\\' && c != ':';
        });
        if (!plain) return whole(text);
        if (!known_ || folder != folder_) enter(folder);
        if (!named_) return false;
        path.resize(path_size_);
        key.resize(key_size_);
        location.resize(location_size_);
        for (const auto letter : name) {
            const auto c = static_cast<char>(letter);
            path.push_back(c);
            key.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + 0x20) : c);
        }
        location.append(path, path_size_);
        return true;
    }

private:
    using Letter = fs::path::value_type;
    using Text = std::basic_string_view<Letter>;

    [[nodiscard]] static bool separator(const Letter c) noexcept { return c == '/' || c == fs::path::preferred_separator; }

    void enter(const Text folder) {
        folder_ = folder;
        known_ = true;
        const fs::path relative(folder);
        const auto virtual_folder = mount_point_.resolve_filesystem(relative);
        named_ = virtual_folder.has_value();
        path = named_ ? virtual_folder->str() : std::string();
        key = named_ ? virtual_folder->key() : std::string();
        if (!path.empty()) {
            path.push_back('/');
            key.push_back('/');
        }
        location = utf8(relative);
        path_size_ = path.size();
        key_size_ = key.size();
        location_size_ = location.size();
    }

    [[nodiscard]] bool whole(const Text text) {
        known_ = false; // the folder's part is written over
        const fs::path relative(text);
        const auto virtual_path = mount_point_.resolve_filesystem(relative);
        if (!virtual_path || virtual_path->empty()) return false;
        path = virtual_path->str();
        key = virtual_path->key();
        location = utf8(relative);
        return true;
    }

    const VirtualPath& mount_point_;
    fs::path::string_type root_;
    fs::path::string_type folder_;
    bool known_ = false;
    bool named_ = false;
    std::size_t path_size_ = 0;
    std::size_t key_size_ = 0;
    std::size_t location_size_ = 0;
};

// Every file below `directory` (inclusive) with its size and time; `each`
// returns false to stop there.
template <typename Each>
bool walk_files(const fs::path& directory, Each&& each) {
    std::error_code error;
    for (fs::recursive_directory_iterator it(directory, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        std::error_code entry_error;
        if (!it->is_regular_file(entry_error) || entry_error) continue;
        const auto size = it->file_size(entry_error);
        if (entry_error) continue;
        const auto time = it->last_write_time(entry_error);
        if (entry_error) continue;
        if (!each(it->path(), size, file_time(time))) return false;
    }
    return true;
}

// Adds every file below `directory` (inclusive) to the source's.
void scan_tree(Source& source, const fs::path& directory) {
    FileNames names(source.mount_point, source.location);
    walk_files(directory, [&](const fs::path& file, const std::uint64_t size, const std::int64_t mtime) {
        if (names.take(file)) source.add(names.key, names.path, names.location, {.size = size, .mtime = mtime});
        return true;
    });
}

// The source as it was mounted, without its files.
[[nodiscard]] std::shared_ptr<Source> without_files(const Source& base) {
    auto source = std::make_shared<Source>();
    source->mount_id = base.mount_id;
    source->name = base.name;
    source->layer = base.layer;
    source->priority = base.priority;
    source->order = base.order;
    source->archive = base.archive;
    source->location = base.location;
    source->mount_point = base.mount_point;
    source->archive_stat = base.archive_stat;
    return source;
}

[[nodiscard]] std::shared_ptr<Source> scan_folder(const Source& base) {
    auto source = without_files(base);
    std::error_code error;
    if (!fs::is_directory(source->location, error)) {
        source->error = "folder not found";
        return source;
    }
    scan_tree(*source, source->location);
    return source;
}

// Whether the folder holds what the source knows of it: the same files of the
// same size and time. Makes nothing: the comparison with the disk every three
// minutes is then a walk of the folder.
[[nodiscard]] bool as_known(const Source& source) {
    std::error_code error;
    if (!source.error.empty() || !fs::is_directory(source.location, error)) return false;
    FileNames names(source.mount_point, source.location);
    std::size_t found = 0;
    const bool same = walk_files(source.location, [&](const fs::path& file, const std::uint64_t size, const std::int64_t mtime) {
        if (!names.take(file)) return true;
        const auto known = source.files.find(names.key);
        if (known == source.files.end() || known->second.size != size || known->second.mtime != mtime ||
            known->second.path != names.path || known->second.location != names.location)
            return false;
        ++found;
        return true;
    });
    return same && found == source.files.size();
}

// Applies changes below `changed` relative paths to a copy of `base`.
[[nodiscard]] std::shared_ptr<Source> update_folder(const Source& base, const std::set<fs::path>& changed) {
    auto source = std::make_shared<Source>(base);
    for (const auto& relative : changed) {
        const auto path = source->mount_point.resolve_filesystem(relative);
        if (!path) continue;
        std::erase_if(source->files, [&](const auto& item) {
            const auto key = std::string_view(item.first);
            return key == path->key()
                || (key.size() > path->key().size() && key.starts_with(path->key()) && key[path->key().size()] == '/');
        });
        const auto absolute = source->location / relative;
        std::error_code error;
        if (fs::is_directory(absolute, error)) {
            scan_tree(*source, absolute);
        } else if (const auto stat = stat_file(absolute)) {
            FileNames names(source->mount_point, source->location);
            if (names.take(absolute)) source->add(names.key, names.path, names.location, {.size = stat->size, .mtime = stat->mtime});
        }
    }
    return source;
}

[[nodiscard]] std::optional<std::string> member_text(const ZipReader& zip, const std::string_view name) {
    for (const auto& entry : zip.entries()) {
        if (fold_case(entry.name) == name) {
            std::string error;
            return zip.read(entry, error);
        }
    }
    return std::nullopt;
}

// `Priority = n` from the pack manifest, if any.
[[nodiscard]] std::optional<int> manifest_priority(const ZipReader& zip) {
    const auto text = member_text(zip, "openrts-pack.ini");
    if (!text) return std::nullopt;
    std::size_t at = 0;
    while (at < text->size()) {
        auto end = text->find('\n', at);
        if (end == std::string::npos) end = text->size();
        auto line = std::string_view(*text).substr(at, end - at);
        at = end + 1;
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        auto key = line.substr(0, equals);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.remove_suffix(1);
        while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.remove_prefix(1);
        if (fold_case(key) != "priority") continue;
        try {
            return std::stoi(std::string(line.substr(equals + 1)));
        } catch (...) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::shared_ptr<Source> open_archive(const Source& base) {
    auto source = without_files(base);
    const auto stat = stat_file(source->location);
    if (!stat) {
        source->error = "archive not found";
        return source;
    }
    std::string error;
    auto zip = ZipReader::open(source->location, error);
    if (!zip) {
        source->error = error;
        return source;
    }
    source->archive_stat = *stat;
    if (const auto priority = manifest_priority(*zip)) source->priority = *priority;
    for (std::uint32_t i = 0; i < zip->entries().size(); ++i) {
        const auto& entry = zip->entries()[i];
        if (entry.directory()) continue;
        const auto path = source->mount_point.resolve(std::string_view(entry.name));
        if (!path || path->empty()) continue;
        source->add(path->key(), path->str(), entry.name, {.size = entry.size, .crc = entry.crc32, .zip_index = i});
    }
    source->zip = std::move(zip);
    return source;
}

class MemoryStream final : public VfsStream {
public:
    explicit MemoryStream(std::string data) : data_(std::move(data)) {}
    [[nodiscard]] std::uint64_t size() const override { return data_.size(); }
    [[nodiscard]] std::uint64_t position() const override { return at_; }
    bool seek(const std::uint64_t position) override {
        if (position > data_.size()) return false;
        at_ = static_cast<std::size_t>(position);
        return true;
    }
    std::size_t read(void* buffer, const std::size_t count) override {
        const auto n = (std::min)(count, data_.size() - at_);
        std::memcpy(buffer, data_.data() + at_, n);
        at_ += n;
        return n;
    }

private:
    std::string data_;
    std::size_t at_ = 0;
};

// A byte range of a file on disk: a folder file, or a stored archive member.
class FileRangeStream final : public VfsStream {
public:
    FileRangeStream(std::ifstream file, const std::uint64_t begin, const std::uint64_t size)
        : file_(std::move(file)), begin_(begin), size_(size) {
        file_.seekg(static_cast<std::streamoff>(begin_));
    }
    [[nodiscard]] std::uint64_t size() const override { return size_; }
    [[nodiscard]] std::uint64_t position() const override { return at_; }
    bool seek(const std::uint64_t position) override {
        if (position > size_) return false;
        at_ = position;
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(begin_ + at_));
        return static_cast<bool>(file_);
    }
    std::size_t read(void* buffer, const std::size_t count) override {
        const auto n = static_cast<std::size_t>((std::min<std::uint64_t>)(count, size_ - at_));
        if (n == 0) return 0;
        file_.read(static_cast<char*>(buffer), static_cast<std::streamsize>(n));
        const auto got = static_cast<std::size_t>(file_.gcount());
        at_ += got;
        return got;
    }

private:
    std::ifstream file_;
    std::uint64_t begin_;
    std::uint64_t size_;
    std::uint64_t at_ = 0;
};

} // namespace

// One index generation: the effective file of every path, the providers of
// overridden paths and the directory tree. Immutable once published.
class VfsIndex {
public:
    struct Hit {
        const Source* source = nullptr;
        const SourceFile* file = nullptr;
    };
    struct Directory {
        std::string_view path;
        std::vector<std::string_view> children; // child keys
    };

    std::uint64_t generation{};
    std::vector<std::shared_ptr<const Source>> sources; // lowest priority first
    // The keys are the sources' texts (or `bound_texts`).
    std::unordered_map<std::string_view, Hit> files;
    std::unordered_map<std::string_view, std::vector<const Source*>> providers; // only overridden paths
    std::unordered_map<std::string_view, Directory> directories;
    // The files path mounts show under their targets: copies of the files
    // they show with the path as seen there (a deque: hits point into it).
    std::deque<SourceFile> bound;
    Texts bound_texts; // their paths and keys

    [[nodiscard]] const Hit* find(const VirtualPath& path) const {
        const auto it = files.find(path.key());
        return it == files.end() ? nullptr : &it->second;
    }
};

namespace {

// A path mount as the index applies it (Vfs::mount_path).
struct PathBind {
    std::string from_key, to_key; // case-folded, no trailing '/'
    std::string to_spelled;       // the target as spelled
    bool over = false;
};

// The last `count` '/'-separated parts of a spelled path.
[[nodiscard]] std::string_view last_parts(const std::string_view spelled, std::size_t count) {
    std::size_t at = spelled.size();
    while (count > 0 && at > 0) {
        const auto slash = spelled.rfind('/', at - 1);
        --count;
        if (slash == std::string_view::npos) return spelled;
        if (count == 0) return spelled.substr(slash + 1);
        at = slash;
    }
    return spelled;
}

[[nodiscard]] std::shared_ptr<const VfsIndex> build(std::vector<std::shared_ptr<const Source>> sources,
                                                    const std::uint64_t generation, const std::vector<PathBind>& binds = {}) {
    auto index = std::make_shared<VfsIndex>();
    index->generation = generation;
    std::stable_sort(sources.begin(), sources.end(),
                     [](const auto& a, const auto& b) { return higher_priority(*b, *a); });
    index->sources = std::move(sources);

    std::size_t total = 0;
    for (const auto& source : index->sources) total += source->files.size();
    index->files.reserve(total);

    for (const auto& source : index->sources) {
        for (const auto& [key, file] : source->files) {
            auto [it, inserted] = index->files.try_emplace(key, VfsIndex::Hit{source.get(), &file});
            if (inserted) continue;
            auto& providers = index->providers[key];
            if (providers.empty()) providers.push_back(it->second.source);
            providers.push_back(source.get());
            it->second = {source.get(), &file};
        }
    }

    // A route as a mod (docs/vfs.md, since 2026-12-11): a mod with a route's
    // .trk and its .tdb right in ROUTES/<folder> is that folder alone, what
    // the sources below it have there not shown (a new version of a map over
    // the old one, not mixed with the old one's files). A mod with a .trk
    // alone (a fix of it) is laid over the route as any other.
    {
        std::unordered_map<const Source*, std::size_t> rank;
        for (std::size_t i = 0; i < index->sources.size(); ++i) rank[index->sources[i].get()] = i;
        // The folder key ("routes/<folder>") of a key right in it, else empty.
        const auto route_folder = [](const std::string_view key) -> std::string {
            constexpr std::string_view routes = "routes/";
            if (!key.starts_with(routes)) return {};
            const auto slash = key.find('/', routes.size());
            if (slash == std::string_view::npos || key.find('/', slash + 1) != std::string_view::npos) return {};
            return std::string(key.substr(0, slash));
        };
        std::unordered_map<std::string, const Source*> whole; // folder key -> the mod it is
        for (const auto& source : index->sources) {
            if (source->layer != VfsLayer::mod) continue;
            std::unordered_set<std::string> tracks, databases;
            for (const auto& [key, file] : source->files) {
                const auto folder = route_folder(key);
                if (folder.empty()) continue;
                if (key.ends_with(".trk")) tracks.insert(folder);
                if (key.ends_with(".tdb")) databases.insert(folder);
            }
            // Sources lowest first: a later mod's whole route wins.
            for (const auto& folder : tracks)
                if (databases.contains(folder)) whole[folder] = source.get();
        }
        if (!whole.empty()) {
            for (auto it = index->files.begin(); it != index->files.end();) {
                const auto key = it->first;
                const auto second = key.starts_with("routes/") ? key.find('/', 7) : std::string_view::npos;
                const auto found = second == std::string_view::npos ? whole.end() : whole.find(std::string(key.substr(0, second)));
                if (found != whole.end() && rank[it->second.source] < rank[found->second]) {
                    index->providers.erase(key);
                    it = index->files.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }

    // Path mounts, in mount order, each over what the sources give (not over
    // another path mount's files): a copy of each file under the source
    // folder, its path as seen under the target, read from its own source.
    std::unordered_set<std::string_view> bound_keys;
    for (const auto& bind : binds) {
        const std::string prefix = bind.from_key.empty() ? std::string() : bind.from_key + "/";
        std::vector<std::pair<std::string_view, VfsIndex::Hit>> shown;
        for (const auto& [key, hit] : index->files) {
            if (bound_keys.contains(key)) continue; // another path mount's
            if (key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0) shown.emplace_back(key, hit);
        }
        for (const auto& [key, hit] : shown) {
            const std::string relative(key.substr(prefix.size()));
            const std::string target = bind.to_key.empty() ? relative : bind.to_key + "/" + relative;
            const auto it = index->files.find(target);
            if (it != index->files.end() && !bind.over) continue; // the target's own file stays
            const auto shown_key = index->bound_texts.keep(target);
            const auto parts = static_cast<std::size_t>(std::count(relative.begin(), relative.end(), '/')) + 1;
            SourceFile copy = *hit.file;
            const std::string below(last_parts(hit.file->path, parts));
            copy.path = index->bound_texts.keep(bind.to_spelled.empty() ? below : bind.to_spelled + "/" + below);
            index->bound.push_back(copy);
            const VfsIndex::Hit bound_hit{hit.source, &index->bound.back()};
            bound_keys.insert(shown_key);
            if (it == index->files.end()) {
                index->files.emplace(shown_key, bound_hit);
            } else {
                auto& providers = index->providers[shown_key];
                if (providers.empty()) providers.push_back(it->second.source);
                providers.push_back(hit.source);
                it->second = bound_hit;
            }
        }
    }

    // The folders: each file goes to its folder, a folder met for the first
    // time to its own.
    index->directories[std::string_view{}] = {};
    for (const auto& [key, hit] : index->files) {
        std::string_view child = key;
        std::string_view spelled = hit.file->path;
        while (true) {
            const auto slash = child.rfind('/');
            const auto parent = slash == std::string_view::npos ? std::string_view{} : child.substr(0, slash);
            const auto spelled_slash = spelled.rfind('/');
            spelled = spelled.substr(0, spelled_slash == std::string_view::npos ? 0 : spelled_slash);
            const auto [dir, created] = index->directories.try_emplace(parent);
            if (created) dir->second.path = spelled;
            dir->second.children.push_back(child);
            if (!created) break;
            child = parent;
        }
    }
    for (auto& [key, dir] : index->directories) {
        std::sort(dir.children.begin(), dir.children.end());
        // A file in one source and a folder in another: there twice.
        dir.children.erase(std::unique(dir.children.begin(), dir.children.end()), dir.children.end());
    }
    return index;
}

// Paths whose effective version differs between two generations, limited to
// `candidates` (the keys touched by the sources that changed).
[[nodiscard]] std::vector<VirtualPath> diff(const VfsIndex* before, const VfsIndex& after,
                                            const std::unordered_set<std::string>& candidates) {
    std::vector<VirtualPath> changed;
    for (const auto& key : candidates) {
        const VfsIndex::Hit* old_hit = nullptr;
        if (before) {
            if (const auto it = before->files.find(key); it != before->files.end()) old_hit = &it->second;
        }
        const auto it = after.files.find(key);
        const VfsIndex::Hit* new_hit = it == after.files.end() ? nullptr : &it->second;
        const bool same = (old_hit == nullptr) == (new_hit == nullptr)
            && (!old_hit
                || (old_hit->source->mount_id == new_hit->source->mount_id
                    && old_hit->file->same_content(*new_hit->file)));
        if (same) continue;
        const auto& spelled = new_hit ? new_hit->file->path : old_hit->file->path;
        if (auto path = VirtualPath::parse(spelled)) changed.push_back(std::move(*path));
    }
    std::sort(changed.begin(), changed.end());
    return changed;
}

[[nodiscard]] std::string hex_hash(const std::string& text) {
    std::uint64_t hash = 1469598103934665603ull; // FNV-1a
    for (const auto c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull;
    }
    static constexpr char digits[] = "0123456789abcdef";
    std::string result(16, '0');
    for (int i = 15; i >= 0; --i, hash >>= 4) result[static_cast<std::size_t>(i)] = digits[hash & 0xF];
    return result;
}

} // namespace

struct Vfs::Impl {
    struct Mount {
        std::size_t id{};
        std::shared_ptr<const Source> source;
        std::optional<std::size_t> pack_directory; // auto-mounted by this pack directory
        // Pending work for the background thread.
        bool full_rescan = false;
        std::set<fs::path> changed;
        bool archive_check = false;
        std::optional<FileStat> archive_seen; // stat at the previous check, for stability
        bool polled = false;                  // no native watcher
    };
    struct PackDirectory {
        fs::path directory;
        VfsLayer layer{};
        bool dirty = false;
        bool polled = false;
    };
    struct Watch {
        enum class Kind { folder, pack_directory, archive_parent } kind{};
        std::size_t target{}; // mount id or pack directory index
        fs::path directory;
        std::unique_ptr<detail::DirectoryWatcher> watcher;
    };
    struct RawEvent {
        std::size_t watch{};
        detail::WatchEvent event;
    };

    // Mounts and rebuilds; `work` serialises the watcher thread with
    // rescan_all() and mounting.
    mutable std::mutex work;
    std::vector<Mount> mounts;
    std::vector<PackDirectory> pack_directories;
    struct PathMount {
        std::size_t id{};
        VirtualPath source, target;
        bool over = false;
    };
    std::vector<PathMount> path_mounts; // in mount order
    std::size_t next_mount_id = 1;
    std::uint64_t next_order = 0;
    std::uint64_t next_generation = 1;

    std::atomic<std::shared_ptr<const VfsIndex>> index{std::make_shared<VfsIndex>()};

    std::mutex changes_mutex;
    std::vector<VirtualPath> changes;

    // Watching.
    VfsWatchOptions watch_options;
    std::vector<Watch> watches;
    std::mutex events_mutex;
    std::condition_variable events_signal;
    std::vector<RawEvent> events;
    std::thread worker;
    std::atomic<bool> stopping{false};
    std::atomic<bool> watching{false};
    std::atomic<std::size_t> rescans{0};
    std::atomic<std::size_t> lost_event_rescans{0};

    [[nodiscard]] std::shared_ptr<const VfsIndex> snapshot() const { return index.load(); }

    [[nodiscard]] Mount* find_mount(const std::size_t id) {
        const auto it = std::find_if(mounts.begin(), mounts.end(), [&](const Mount& m) { return m.id == id; });
        return it == mounts.end() ? nullptr : &*it;
    }

    std::size_t add_mount(const fs::path& location, VfsMountOptions options, const bool archive,
                          std::optional<std::size_t> pack_directory = std::nullopt) {
        Source source;
        source.mount_id = next_mount_id++;
        source.name = options.name.empty() ? utf8(location.filename()) : options.name;
        source.layer = options.layer;
        source.priority = options.priority;
        source.order = next_order++;
        source.archive = archive;
        source.location = location;
        source.mount_point = options.mount_point;
        mounts.push_back({
            .id = source.mount_id,
            .source = archive ? open_archive(source) : scan_folder(source),
            .pack_directory = pack_directory,
        });
        return source.mount_id;
    }

    // Mounts new archives of a pack directory and drops vanished ones.
    void sync_pack_directory(const std::size_t index_of_directory) {
        const auto& directory = pack_directories[index_of_directory];
        std::set<fs::path> present;
        std::error_code error;
        for (fs::directory_iterator it(directory.directory, error), end; !error && it != end; it.increment(error)) {
            std::error_code entry_error;
            if (!it->is_regular_file(entry_error)) continue;
            if (fold_case(utf8(it->path().extension())) != ".zip") continue;
            present.insert(it->path());
        }
        std::erase_if(mounts, [&](const Mount& mount) {
            return mount.pack_directory == index_of_directory && !present.contains(mount.source->location);
        });
        for (const auto& archive : present) {
            const bool known = std::any_of(mounts.begin(), mounts.end(), [&](const Mount& mount) {
                return mount.pack_directory == index_of_directory && mount.source->location == archive;
            });
            if (known) continue;
            add_mount(archive, {.layer = directory.layer}, true, index_of_directory);
        }
    }

    // Builds and publishes a new generation; returns the changed paths, which
    // are also queued for poll_changes(). `touched` are keys of sources that
    // changed (old and new contents).
    std::vector<VirtualPath> publish(const std::unordered_set<std::string>& touched) {
        std::vector<std::shared_ptr<const Source>> sources;
        sources.reserve(mounts.size());
        for (const auto& mount : mounts) sources.push_back(mount.source);
        std::vector<PathBind> binds;
        for (const auto& mount : path_mounts)
            binds.push_back({.from_key = mount.source.key(), .to_key = mount.target.key(), .to_spelled = mount.target.str(), .over = mount.over});
        // A changed file under a path mount's source changes what its target
        // shows too.
        auto touched_too = touched;
        for (const auto& bind : binds) {
            const std::string prefix = bind.from_key.empty() ? std::string() : bind.from_key + "/";
            for (const auto& key : touched)
                if (key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0)
                    touched_too.insert(bind.to_key.empty() ? key.substr(prefix.size()) : bind.to_key + "/" + key.substr(prefix.size()));
        }
        const auto before = snapshot();
        auto after = build(std::move(sources), next_generation++, binds);
        auto changed = diff(before.get(), *after, touched_too);

        index.store(std::move(after));
        if (!changed.empty()) {
            const std::scoped_lock lock(changes_mutex);
            changes.insert(changes.end(), changed.begin(), changed.end());
        }
        return changed;
    }

    static void touch(std::unordered_set<std::string>& touched, const Source& source) {
        for (const auto& [key, _] : source.files) touched.emplace(key);
    }

    // Applies all pending mount work (caller holds `work`). `force` skips the
    // archive stability check (rescan_all).
    std::vector<VirtualPath> process(const bool force) {
        std::unordered_set<std::string> touched;
        std::vector<std::shared_ptr<const Source>> as_before; // looked at again and not changed
        bool any = false;

        // Pack directories first: they add and remove mounts.
        for (std::size_t i = 0; i < pack_directories.size(); ++i) {
            if (!pack_directories[i].dirty) continue;
            pack_directories[i].dirty = false;
            std::vector<std::shared_ptr<const Source>> old;
            for (const auto& mount : mounts) {
                if (mount.pack_directory == i) old.push_back(mount.source);
            }
            sync_pack_directory(i);
            for (const auto& source : old) {
                const bool still = std::any_of(mounts.begin(), mounts.end(), [&](const Mount& m) { return m.source == source; });
                if (!still) {
                    touch(touched, *source);
                    any = true;
                }
            }
            for (auto& mount : mounts) {
                if (mount.pack_directory != i) continue;
                const bool fresh = std::none_of(old.begin(), old.end(), [&](const auto& s) { return s == mount.source; });
                if (fresh) {
                    touch(touched, *mount.source);
                    any = true;
                } else {
                    mount.archive_check = true;
                }
            }
        }

        for (auto& mount : mounts) {
            const auto& source = *mount.source;
            std::shared_ptr<const Source> next;
            if (source.archive && mount.archive_check) {
                const auto stat = stat_file(source.location);
                if (!force && stat && mount.archive_seen != stat) {
                    // Still being written or just changed: check again after
                    // the next quiet period.
                    mount.archive_seen = stat;
                    continue;
                }
                mount.archive_check = false;
                mount.archive_seen.reset();
                if (stat && *stat == source.archive_stat && source.error.empty()) continue;
                auto reopened = open_archive(source);
                if (!reopened->error.empty() && stat) {
                    // Corrupt or half-written: keep the old mount.
                    auto kept = std::make_shared<Source>(source);
                    kept->error = reopened->error;
                    next = std::move(kept);
                } else {
                    next = std::move(reopened);
                }
                ++rescans;
            } else if (!source.archive && mount.full_rescan) {
                if (as_known(source)) as_before.push_back(mount.source);
                else next = scan_folder(source);
                ++rescans;
            } else if (!source.archive && !mount.changed.empty()) {
                next = update_folder(source, mount.changed);
            }
            mount.full_rescan = false;
            mount.changed.clear();
            if (!next) continue;
            touch(touched, source);
            touch(touched, *next);
            mount.source = std::move(next);
            any = true;
        }
        // Nothing new (the comparison every three minutes, mostly): the index
        // stays as it is, with all that was made from this state of the files.
        if (!any) return {};
        for (const auto& source : as_before) touch(touched, *source);
        return publish(touched);
    }

    [[nodiscard]] bool pending_archive_checks() const {
        return std::any_of(mounts.begin(), mounts.end(), [](const Mount& m) { return m.archive_check; });
    }

    void mark_everything(const bool lost_events) {
        for (auto& mount : mounts) {
            if (mount.source->archive) {
                mount.archive_check = true;
            } else {
                mount.full_rescan = true;
            }
        }
        for (auto& directory : pack_directories) directory.dirty = true;
        if (lost_events) ++lost_event_rescans;
    }

    void route(const RawEvent& raw) {
        if (raw.watch >= watches.size()) return;
        const auto& watch = watches[raw.watch];
        switch (watch.kind) {
        case Watch::Kind::folder:
            if (auto* mount = find_mount(watch.target)) {
                if (raw.event.overflow) {
                    mount->full_rescan = true;
                    ++lost_event_rescans;
                } else {
                    mount->changed.insert(raw.event.relative);
                }
            }
            break;
        case Watch::Kind::pack_directory:
            if (watch.target < pack_directories.size()) pack_directories[watch.target].dirty = true;
            break;
        case Watch::Kind::archive_parent:
            if (auto* mount = find_mount(watch.target)) {
                const auto name = fold_case(utf8(raw.event.relative.filename()));
                if (raw.event.overflow || name == fold_case(utf8(mount->source->location.filename()))) {
                    mount->archive_check = true;
                }
            }
            break;
        }
    }

    void create_watches() {
        watches.clear();
        const auto add = [&](Watch::Kind kind, const std::size_t target, const fs::path& directory) {
            const auto slot = watches.size();
            std::string error;
            auto watcher = detail::DirectoryWatcher::create(
                directory,
                [this, slot](const detail::WatchEvent& event) {
                    {
                        const std::scoped_lock lock(events_mutex);
                        events.push_back({slot, event});
                    }
                    events_signal.notify_one();
                },
                error);
            const bool polled = watcher == nullptr;
            watches.push_back({kind, target, directory, std::move(watcher)});
            return polled;
        };
        for (auto& mount : mounts) {
            if (mount.pack_directory) continue; // covered by the directory watch
            if (mount.source->archive) {
                mount.polled = add(Watch::Kind::archive_parent, mount.id, mount.source->location.parent_path());
            } else {
                mount.polled = add(Watch::Kind::folder, mount.id, mount.source->location);
            }
        }
        for (std::size_t i = 0; i < pack_directories.size(); ++i) {
            pack_directories[i].polled = add(Watch::Kind::pack_directory, i, pack_directories[i].directory);
        }
    }

    void run() {
        using clock = std::chrono::steady_clock;
        auto last_event = clock::now();
        auto last_reconcile = clock::now();
        auto last_poll = clock::now();
        bool pending = false;

        while (!stopping) {
            std::vector<RawEvent> batch;
            {
                std::unique_lock lock(events_mutex);
                events_signal.wait_for(lock, std::chrono::milliseconds(100),
                                       [&] { return stopping || !events.empty(); });
                batch.swap(events);
            }
            if (stopping) return;
            const auto now = clock::now();

            const std::scoped_lock lock(work);
            if (!batch.empty()) {
                for (const auto& raw : batch) route(raw);
                last_event = now;
                pending = true;
            }

            // A watch that broke may have missed events: re-arm it and rescan.
            for (auto& watch : watches) {
                if (!watch.watcher || watch.watcher->healthy()) continue;
                std::string error;
                const auto slot = static_cast<std::size_t>(&watch - watches.data());
                watch.watcher = detail::DirectoryWatcher::create(
                    watch.directory,
                    [this, slot](const detail::WatchEvent& event) {
                        {
                            const std::scoped_lock events_lock(events_mutex);
                            events.push_back({slot, event});
                        }
                        events_signal.notify_one();
                    },
                    error);
                route({slot, {.overflow = true}});
                last_event = now;
                pending = true;
            }

            if (now - last_poll >= watch_options.poll_interval) {
                last_poll = now;
                for (auto& mount : mounts) {
                    if (!mount.polled) continue;
                    if (mount.source->archive) {
                        mount.archive_check = true;
                    } else {
                        mount.full_rescan = true;
                    }
                    pending = true;
                }
                for (auto& directory : pack_directories) {
                    if (directory.polled) {
                        directory.dirty = true;
                        pending = true;
                    }
                }
            }
            if (watch_options.reconcile_interval.count() > 0 && now - last_reconcile >= watch_options.reconcile_interval) {
                last_reconcile = now;
                mark_everything(false);
                pending = true;
            }

            if (pending && now - last_event >= watch_options.debounce) {
                process(false);
                pending = pending_archive_checks();
                if (pending) last_event = now; // re-check archive stability later
            }
        }
    }
};

Vfs::Vfs() : impl_(std::make_unique<Impl>()) {}

Vfs::~Vfs() {
    stop_watching();
}

std::size_t Vfs::mount_directory(const fs::path& root, VfsMountOptions options) {
    const std::scoped_lock lock(impl_->work);
    const auto id = impl_->add_mount(root, std::move(options), false);
    if (impl_->watching) impl_->create_watches(); // a mount made while watching is watched too
    return id;
}

std::size_t Vfs::mount_zip(const fs::path& archive, VfsMountOptions options) {
    const std::scoped_lock lock(impl_->work);
    const auto id = impl_->add_mount(archive, std::move(options), true);
    if (impl_->watching) impl_->create_watches(); // a mount made while watching is watched too
    return id;
}

void Vfs::mount_pack_directory(const fs::path& directory, const VfsLayer layer) {
    const std::scoped_lock lock(impl_->work);
    impl_->pack_directories.push_back({.directory = directory, .layer = layer});
    impl_->sync_pack_directory(impl_->pack_directories.size() - 1);
}

std::size_t Vfs::mount_path(const VirtualPath& source, const VirtualPath& target, const bool over) {
    const std::scoped_lock lock(impl_->work);
    const auto id = impl_->next_mount_id++;
    impl_->path_mounts.push_back({.id = id, .source = source, .target = target, .over = over});
    return id;
}

bool Vfs::unmount(const std::size_t id) {
    const std::scoped_lock lock(impl_->work);
    const auto path_mounts = std::erase_if(impl_->path_mounts, [&](const Impl::PathMount& mount) { return mount.id == id; });
    const auto mounts = std::erase_if(impl_->mounts, [&](const Impl::Mount& mount) { return mount.id == id; });
    if (mounts > 0 && impl_->watching) impl_->create_watches(); // its watch goes with it
    return path_mounts + mounts > 0;
}

void Vfs::build_index() {
    const std::scoped_lock lock(impl_->work);
    impl_->publish({}); // the initial build reports no changes
}

bool Vfs::exists(const VirtualPath& path) const {
    return impl_->snapshot()->find(path) != nullptr;
}

bool Vfs::is_directory(const VirtualPath& path) const {
    const auto index = impl_->snapshot();
    return index->directories.contains(path.key());
}

std::optional<std::string> Vfs::read(const VirtualPath& path, std::string* error) const {
    const auto index = impl_->snapshot();
    const auto* hit = index->find(path);
    std::string message;
    if (!hit) {
        if (error) *error = "Not found: " + path.str();
        return std::nullopt;
    }
    auto data = hit->source->read(*hit->file, message);
    if (!data && error) *error = message;
    return data;
}

std::optional<std::string> Vfs::read_below_path_mounts(const VirtualPath& path, std::string* error) const {
    const auto index = impl_->snapshot();
    // The sources lowest first.
    for (auto it = index->sources.rbegin(); it != index->sources.rend(); ++it) {
        const auto file = (*it)->files.find(path.key());
        if (file == (*it)->files.end()) continue;
        std::string message;
        auto data = (*it)->read(file->second, message);
        if (!data && error) *error = message;
        return data;
    }
    if (error) *error = "Not found: " + path.str();
    return std::nullopt;
}

std::unique_ptr<VfsStream> Vfs::open(const VirtualPath& path, std::string* error) const {
    const auto index = impl_->snapshot();
    const auto* hit = index->find(path);
    if (!hit) {
        if (error) *error = "Not found: " + path.str();
        return nullptr;
    }
    const auto& source = *hit->source;
    std::string message;
    if (!source.archive) {
        const auto file = source.location / fs::path(std::u8string(hit->file->location.begin(), hit->file->location.end()));
        std::ifstream input(file, std::ios::binary);
        if (!input) {
            if (error) *error = "Cannot open " + utf8(file);
            return nullptr;
        }
        return std::make_unique<FileRangeStream>(std::move(input), 0, hit->file->size);
    }
    const auto& entry = source.zip->entries()[hit->file->zip_index];
    if (static_cast<ZipMethod>(entry.method) == ZipMethod::stored) {
        if (const auto offset = source.zip->data_offset(entry, message)) {
            std::ifstream input(source.location, std::ios::binary);
            if (input) return std::make_unique<FileRangeStream>(std::move(input), *offset, entry.size);
        }
    } else if (auto data = source.read(*hit->file, message)) {
        return std::make_unique<MemoryStream>(std::move(*data));
    }
    if (error) *error = message;
    return nullptr;
}

std::vector<VfsEntry> Vfs::list(const VirtualPath& directory) const {
    const auto index = impl_->snapshot();
    std::vector<VfsEntry> result;
    const auto dir = index->directories.find(directory.key());
    if (dir == index->directories.end()) return result;
    for (const auto& child : dir->second.children) {
        if (const auto file = index->files.find(child); file != index->files.end()) {
            if (auto path = VirtualPath::parse(file->second.file->path)) {
                result.push_back({.path = std::move(*path), .directory = false, .size = file->second.file->size});
            }
        } else if (const auto sub = index->directories.find(child); sub != index->directories.end()) {
            if (auto path = VirtualPath::parse(sub->second.path)) result.push_back({.path = std::move(*path), .directory = true});
        }
    }
    return result;
}

std::optional<VfsOrigin> Vfs::origin(const VirtualPath& path) const {
    const auto index = impl_->snapshot();
    const auto* hit = index->find(path);
    if (!hit) return std::nullopt;
    const auto& source = *hit->source;
    VfsOrigin result{
        .source_id = source.mount_id,
        .source_name = source.name,
        .layer = source.layer,
        .archive = source.archive,
        .location = source.location,
        .size = hit->file->size,
    };
    if (source.archive) {
        result.member = hit->file->location;
    } else {
        result.location = source.location / fs::path(std::u8string(hit->file->location.begin(), hit->file->location.end()));
    }
    return result;
}

std::vector<VfsConflict> Vfs::conflicts() const {
    const auto index = impl_->snapshot();
    std::vector<VfsConflict> result;
    for (const auto& [key, providers] : index->providers) {
        const auto& file = index->files.at(key);
        auto path = VirtualPath::parse(file.file->path);
        if (!path) continue;
        VfsConflict conflict{.path = std::move(*path)};
        for (const auto* source : providers) {
            conflict.sources.push_back(std::string(to_string(source->layer)) + ":" + source->name);
        }
        result.push_back(std::move(conflict));
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    return result;
}

std::vector<VfsSourceInfo> Vfs::sources() const {
    const auto index = impl_->snapshot();
    std::vector<VfsSourceInfo> result;
    for (const auto& source : index->sources) {
        result.push_back({
            .id = source->mount_id,
            .name = source->name,
            .layer = source->layer,
            .priority = source->priority,
            .archive = source->archive,
            .location = source->location,
            .mount_point = source->mount_point,
            .files = source->files.size(),
            .error = source->error,
        });
    }
    return result;
}

VfsStats Vfs::stats() const {
    const auto index = impl_->snapshot();
    return {
        .generation = index->generation,
        .sources = index->sources.size(),
        .files = index->files.size(),
        .directories = index->directories.size(),
        .conflicts = index->providers.size(),
        .rescans = impl_->rescans,
        .lost_event_rescans = impl_->lost_event_rescans,
        .watching = impl_->watching,
    };
}

std::uint64_t Vfs::generation() const {
    return impl_->snapshot()->generation;
}

std::optional<fs::path> Vfs::real_path(const VirtualPath& path, const fs::path& cache_root, std::string* error) const {
    const auto index = impl_->snapshot();
    const auto* hit = index->find(path);
    if (!hit) {
        if (error) *error = "Not found: " + path.str();
        return std::nullopt;
    }
    const auto& source = *hit->source;
    if (!source.archive) {
        return source.location / fs::path(std::u8string(hit->file->location.begin(), hit->file->location.end()));
    }

    const auto stamp = utf8(source.location) + "|" + std::to_string(source.archive_stat.size) + "|"
        + std::to_string(source.archive_stat.mtime);
    const auto target = cache_root / "extracted" / hex_hash(stamp) / path.to_filesystem();
    if (const auto existing = stat_file(target); existing && existing->size == hit->file->size) return target;

    std::string message;
    const auto data = source.read(*hit->file, message);
    if (!data) {
        if (error) *error = message;
        return std::nullopt;
    }
    std::error_code fs_error;
    fs::create_directories(target.parent_path(), fs_error);
    auto temporary = target;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(data->data(), static_cast<std::streamsize>(data->size()));
        if (!out) {
            if (error) *error = "Cannot write " + utf8(temporary);
            return std::nullopt;
        }
    }
    fs::rename(temporary, target, fs_error);
    if (fs_error) {
        if (error) *error = fs_error.message();
        return std::nullopt;
    }
    return target;
}

void Vfs::start_watching(const VfsWatchOptions options) {
    if (impl_->watching) return;
    {
        const std::scoped_lock lock(impl_->work);
        impl_->watch_options = options;
        impl_->stopping = false;
        impl_->create_watches();
    }
    impl_->watching = true;
    impl_->worker = std::thread([impl = impl_.get()] { impl->run(); });
}

void Vfs::stop_watching() {
    if (!impl_->watching) return;
    impl_->stopping = true;
    impl_->events_signal.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
    const std::scoped_lock lock(impl_->work);
    impl_->watches.clear();
    impl_->watching = false;
}

std::vector<VirtualPath> Vfs::poll_changes() {
    std::vector<VirtualPath> result;
    {
        const std::scoped_lock lock(impl_->changes_mutex);
        result.swap(impl_->changes);
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

std::vector<VirtualPath> Vfs::rescan_all() {
    const std::scoped_lock lock(impl_->work);
    impl_->mark_everything(true);
    return impl_->process(true);
}

std::vector<VirtualPath> Vfs::rescan_in(const fs::path& folder) {
    const std::scoped_lock lock(impl_->work);
    const auto wanted = folder.lexically_normal();
    for (auto& mount : impl_->mounts) {
        if (mount.source->location.parent_path().lexically_normal() != wanted) continue;
        if (mount.source->archive) mount.archive_check = true;
        else mount.full_rescan = true;
    }
    return impl_->process(true);
}

} // namespace openrts::core
