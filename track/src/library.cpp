// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/library.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>

#include <openrts/track/components.hpp>
#include <openrts/track/network.hpp>

namespace openrts::track {
namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

} // namespace

std::string piece_key(const std::string_view path) {
    std::string key = lower(std::string(path));
    std::replace(key.begin(), key.end(), '\\', '/');
    while (key.starts_with("./")) key.erase(0, 2);
    while (key.starts_with("/")) key.erase(0, 1);
    return key;
}

bool is_piece_file(const std::string_view name) {
    return name.size() > piece_file_suffix.size() && lower(std::string(name.substr(name.size() - piece_file_suffix.size()))) == piece_file_suffix;
}

std::vector<PieceFile> read_piece_files(const fs::path& content) {
    std::vector<PieceFile> out;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(content, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || !is_piece_file(utf8(it->path().filename()))) continue;
        PieceFile file;
        file.path = utf8(fs::relative(it->path(), content, ec));
        std::ifstream input(it->path(), std::ios::binary);
        file.bytes.assign(std::istreambuf_iterator<char>(input), {});
        auto loaded = load_piece(file.bytes);
        if (!loaded.ok()) file.error = loaded.error;
        else if (loaded.piece.connectors.empty() || loaded.piece.paths.empty()) file.error = "no connectors or no paths";
        else file.piece = std::make_shared<const TrackPieceDefinition>(std::move(loaded.piece));
        out.push_back(std::move(file));
    }
    std::sort(out.begin(), out.end(), [](const PieceFile& a, const PieceFile& b) { return piece_key(a.path) < piece_key(b.path); });
    return out;
}

OwnPieces own_pieces(const std::vector<PieceFile>& files) {
    OwnPieces out;
    for (const auto& f : files)
        if (f.piece) out.emplace(piece_key(f.path), f.piece);
    return out;
}

PieceSource library_piece_source(std::shared_ptr<const formats::TrackSectionLibrary> sections, std::shared_ptr<const OwnPieces> own,
                                 PieceReader read) {
    struct Cache {
        std::shared_ptr<const formats::TrackSectionLibrary> sections;
        std::shared_ptr<const OwnPieces> own;
        PieceReader read;
        std::mutex mutex;
        std::map<std::uint32_t, std::shared_ptr<const TrackPieceDefinition>> shapes;
        std::map<std::string, std::shared_ptr<const TrackPieceDefinition>> files;
    };
    auto cache = std::make_shared<Cache>();
    cache->sections = std::move(sections);
    cache->own = std::move(own);
    cache->read = std::move(read);
    return with_mirroring([cache](const TrackPiece& piece) -> std::shared_ptr<const TrackPieceDefinition> {
        // Its own file (none found: its shape, if it has one).
        if (!piece.piece.path.empty()) {
            const auto key = piece_key(piece.piece.path);
            if (cache->own)
                if (const auto it = cache->own->find(key); it != cache->own->end()) return it->second;
            if (cache->read) {
                const std::lock_guard lock(cache->mutex);
                auto [it, inserted] = cache->files.try_emplace(key);
                if (inserted) {
                    auto loaded = load_piece(cache->read(piece.piece.path));
                    if (loaded.ok() && !loaded.piece.connectors.empty() && !loaded.piece.paths.empty())
                        it->second = std::make_shared<const TrackPieceDefinition>(std::move(loaded.piece));
                }
                if (it->second) return it->second;
            }
        }
        if (!piece.msts_shape || !cache->sections) return nullptr;
        const std::lock_guard lock(cache->mutex);
        auto [it, inserted] = cache->shapes.try_emplace(*piece.msts_shape);
        if (inserted)
            if (const auto* shape = cache->sections->shape(*piece.msts_shape)) {
                std::string error;
                auto made = piece_from_msts(*shape, *cache->sections, error);
                if (error.empty() && !made.connectors.empty()) it->second = std::make_shared<const TrackPieceDefinition>(std::move(made));
            }
        return it->second;
    });
}

std::string shape_piece_text(const formats::TrackShapeDefinition& shape, const formats::TrackSectionLibrary& sections, std::string& error) {
    error.clear();
    auto piece = piece_from_msts(shape, sections, error);
    if (!error.empty()) return {};
    if (piece.connectors.empty() || piece.paths.empty()) {
        error = "the shape has no paths";
        return {};
    }
    auto name = shape.file_name;
    if (const auto dot = name.rfind('.'); dot != std::string::npos) name.erase(dot);
    piece.name = name;
    return save_piece(piece);
}

std::string new_piece_path(const std::string_view name, const std::vector<std::string>& taken) {
    std::string safe;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        safe += (u < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') ? '_' : c;
    }
    while (!safe.empty() && (safe.back() == '.' || safe.back() == ' ')) safe.pop_back();
    if (safe.empty()) safe = "piece";
    const std::set<std::string> used(taken.begin(), taken.end());
    for (int n = 1;; ++n) {
        auto path = "Track/" + safe + (n == 1 ? std::string() : "_" + std::to_string(n)) + std::string(piece_file_suffix);
        if (!used.contains(piece_key(path))) return path;
    }
}

} // namespace openrts::track
