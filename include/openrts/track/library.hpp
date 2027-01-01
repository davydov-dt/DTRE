// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track library (docs/editor.md stage 4, part 7): the pieces track is
// laid of. tsection.dat's TrackShapes (GLOBAL's with the route's over it)
// and the project's own pieces, `.trackpiece.json5` files anywhere in its
// Content (Russian turnouts and crossovers among them: their geometry and
// models come from their authors, none are in the repository). A
// TrackPiece names its own piece by its file (`piece`, the path in
// Content, which is the built route's folder too), a shape by its number
// (`msts_shape`); the file wins when both are set.
//
// An own piece without a model is drawn as its paths of bent track
// (track/placements.hpp); built, it is a TrackShape of the route's own
// tsection.dat (track/build.hpp), so its junction has its main route.

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/track_sections.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>

namespace openrts::track {

inline constexpr std::string_view piece_file_suffix = ".trackpiece.json5";

// The key an own piece is found by: its path with '/', folded to lower
// case ASCII, no "./" in front.
[[nodiscard]] std::string piece_key(std::string_view path);
// Whether a file name is a piece's (".trackpiece.json5", any case).
[[nodiscard]] bool is_piece_file(std::string_view name);

// An own piece's file: its path in Content ('/'), the piece read (or why
// not), the file's bytes (the build's key).
struct PieceFile {
    std::string path;
    std::shared_ptr<const TrackPieceDefinition> piece;
    std::string error;
    std::string bytes;
};
// Every piece file under `content`, by path.
[[nodiscard]] std::vector<PieceFile> read_piece_files(const std::filesystem::path& content);

// The own pieces by piece_key.
using OwnPieces = std::map<std::string, std::shared_ptr<const TrackPieceDefinition>>;
[[nodiscard]] OwnPieces own_pieces(const std::vector<PieceFile>& files);

// A piece's definition: an own one by its file (from `own`, else read by
// `read` once, the file's bytes or empty), else the shape's (made of
// `sections` once). Safe from several threads.
using PieceReader = std::function<std::string(const std::string& path)>;
[[nodiscard]] PieceSource library_piece_source(std::shared_ptr<const formats::TrackSectionLibrary> sections,
                                               std::shared_ptr<const OwnPieces> own, PieceReader read = {});

// A shape saved as an own piece's file: its connectors and paths as the
// shape has them, named after its file; "" when the shape cannot be one.
[[nodiscard]] std::string shape_piece_text(const formats::TrackShapeDefinition& shape, const formats::TrackSectionLibrary& sections,
                                           std::string& error);
// Where a new own piece goes in Content: "Track/<name>.trackpiece.json5",
// the name made safe for a file and numbered past those in `taken`
// (piece_key's).
[[nodiscard]] std::string new_piece_path(std::string_view name, const std::vector<std::string>& taken);

} // namespace openrts::track
