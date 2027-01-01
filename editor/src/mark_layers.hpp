// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The overlays' layers of marks and lines (docs/editor.md 3.4, "Marks and
// lines"): their files read and put on the route on a thread of their own
// (editor/map_marks.hpp), the lines of the terrain tiles round the camera
// laid on the ground a little each frame for the game to draw
// (Host::map_lines), the marks' signs and names over the Edit picture, and
// both over the geodata window's map. overlay_tools.* keeps the layers and
// their window.

#include <openrts/editor/host.hpp>
#include <openrts/editor/map_marks.hpp>
#include <openrts/editor/overlays.hpp>

#include <imgui.h>

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace openrts::editor {

// The geodata window's map as it is drawn: Web Mercator, 0..1 over the world.
struct MapPicture {
    ImVec2 pos, size;
    std::array<double, 2> middle{}; // the place in its middle
    double scale = 256.0;           // pixels the world is wide
};

class MarkLayers {
public:
    // `threaded` false: files are read, and lines laid, at once (the tests).
    explicit MarkLayers(bool threaded = true);
    ~MarkLayers();
    MarkLayers(const MarkLayers&) = delete;
    MarkLayers& operator=(const MarkLayers&) = delete;

    struct Frame {
        const FrameState* frame = nullptr;
        const Bridge* bridge = nullptr;
        bool shown = true;
        formats::RouteGeo geo;
        // Another number whenever the ground of a tile is edited.
        std::function<std::uint64_t(const TerrainKey&)> ground_version;
    };
    // What there is of a layer's file.
    struct File {
        bool waiting = true;            // being read or placed
        formats::GeoMarksResult failed; // not read: why (its marks are never there)
        std::shared_ptr<const formats::GeoMarks> marks;
        std::shared_ptr<const PlacedMarks> placed;
    };

    // The project's layers of marks (their files' full paths beside them),
    // by their order, and where the project is; files read before stay read.
    void set(std::vector<std::pair<Overlay, std::filesystem::path>> layers, const formats::RouteGeo& geo);
    // A file read already (as it was added).
    void read_already(const std::filesystem::path& file, std::shared_ptr<const formats::GeoMarks> marks);
    // Files changed on the disk read again (every few seconds).
    void look_again();
    void update(const Frame& frame);
    // Nullptr: no such layer.
    [[nodiscard]] const File* file(const std::string& layer) const;

    void draw_in_picture(ImVec2 pos, ImVec2 size);
    void draw_on_map(ImDrawList* list, const MapPicture& map) const;
    // The shown layers' lines round the camera (nullptr: none).
    [[nodiscard]] std::shared_ptr<const MapLines> lines() const { return frame_.shown ? lines_ : nullptr; }
    // How many signs and names the picture had the last time.
    [[nodiscard]] std::size_t signs_drawn() const noexcept { return signs_drawn_; }
    [[nodiscard]] std::size_t names_drawn() const noexcept { return names_drawn_; }

    // How far from the camera lines and signs are drawn, metres.
    static constexpr double reach = 10000.0;

private:
    struct Entry {
        std::uint32_t id = 0; // its number among all read here
        std::filesystem::file_time_type time{};
        std::uintmax_t size = 0;
        std::uint64_t asked = 0; // the last request's number
        formats::RouteGeo geo;   // what it was asked to be placed by
        File file;
    };
    struct Layer {
        Overlay overlay;
        std::filesystem::path path;
        std::uint32_t id = 0; // Entry's
    };
    struct Request {
        std::filesystem::path path;
        std::uint64_t number = 0;
        std::shared_ptr<const formats::GeoMarks> marks; // read already
        formats::RouteGeo geo;
    };
    struct Answer {
        std::filesystem::path path;
        std::uint64_t number = 0;
        File file;
    };
    // A layer's lines and marks on a terrain tile, their heights known
    // (metres from the tile's centre; y the route's).
    struct Piece {
        std::shared_ptr<const PlacedMarks> of;
        bool fine = false; // near the camera: more points between the file's
        std::uint64_t ground = 0;
        double checked = 0.0; // when its ground was last looked at
        struct Run {
            std::uint32_t line = 0;
            std::vector<glm::vec3> points;
        };
        std::vector<Run> runs;
        std::vector<glm::vec3> marks; // as PlacedMarks::Tile::marks
    };
    using PieceKey = std::pair<std::uint32_t, TerrainKey>; // the layer's file (Entry::id), the tile
    // The piece being made: which of its heights comes next.
    struct Job {
        PieceKey key;
        Piece piece;
        std::size_t run = 0, point = 0;
    };

    [[nodiscard]] Entry& entry_of(const std::filesystem::path& path, bool& made);
    // A layer's pieces, in the order of pieces_.
    template <class F> void each_piece(const Layer& layer, F&& f) const;
    void ask(const std::filesystem::path& path, Entry& entry, bool read_anew);
    [[nodiscard]] static Answer work(const Request& request);
    void run();
    void take_answers();
    void lay_lines(const glm::dvec3& eye);
    [[nodiscard]] double ground_at(const TerrainKey& tile, const glm::vec3& at) const;
    void merge(const TerrainKey& centre);
    [[nodiscard]] std::uint32_t colour(const Overlay& layer, const std::optional<std::uint32_t>& own) const;

    Frame frame_;
    std::vector<Layer> layers_;
    std::map<std::filesystem::path, Entry> files_;
    std::uint64_t requests_ = 0;
    std::uint32_t ids_ = 0;

    std::map<PieceKey, Piece> pieces_;
    std::optional<Job> job_;
    std::shared_ptr<const MapLines> lines_;
    bool changed_ = false; // pieces or looks since the last merge
    double merged_at_ = -1.0;
    TerrainKey centre_{};

    // The marks seen in the picture: whether their names were shown, whether
    // the ground hides them (looked at a few a frame).
    struct Seen {
        bool named = false;
        bool hidden = false;
        std::uint64_t frame = 0, looked = 0;
    };
    std::unordered_map<std::uint64_t, Seen> seen_;
    std::uint64_t frames_ = 0;
    std::size_t signs_drawn_ = 0, names_drawn_ = 0;

    bool threaded_ = true;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<Request> queue_;
    std::vector<Answer> answers_;
    bool stop_ = false;
    std::thread worker_;
};

} // namespace openrts::editor
