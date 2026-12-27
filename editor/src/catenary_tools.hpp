#pragma once

// The map editor's contact line (docs/editor.md, "Contact line"): the Track
// objects tool with "a contact line" chosen. A click on the track starts a
// stretch, the next one ends it: the way between them is found along the
// rails, the masts and the wires over it shown while the mouse moves. The
// masts place themselves (track/catenary_lay.hpp); a chosen stretch's ends
// and masts are dragged along the track. A stretch is one object of the
// track scene (track/catenary.hpp), its steps on its undo; the build writes
// its masts, its wires and its current into the route.

#include <openrts/core/json5.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/catenary_lay.hpp>

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::editor {

class TrackObjectTools;
class TrackTools;

// A stretch's settings (track::TrackCatenary without its masts).
struct CatenarySettings {
    std::string mast; // the masts' model ("": openRTS's own)
    double mast_turn = 0.0;
    bool brackets = false;
    track::CatenarySide side = track::CatenarySide::automatic;
    double span = 0.0; // 0: by the curves' radius
    double height = track::catenary_height;
    double away = track::catenary_away;
    double drop = track::catenary_drop;
    track::CatenaryCurrent current = track::CatenaryCurrent::alternating;
    std::uint32_t wires = 0;
    bool operator==(const CatenarySettings&) const = default;
};
[[nodiscard]] CatenarySettings catenary_settings(const track::TrackCatenary& line);

class CatenaryTools {
public:
    CatenaryTools(TrackObjectTools& objects, TrackTools& track) : objects_(objects), track_(track) {}
    CatenaryTools(const CatenaryTools&) = delete;
    CatenaryTools& operator=(const CatenaryTools&) = delete;

    // The tool's parts (TrackObjectTools calls them while a contact line is
    // what a click places).
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered, const std::optional<glm::dvec3>& cursor);
    void draw_ui();
    bool escape(); // the start taken back, a drag dropped
    // Ctrl+Z: the start taken back, a drag dropped; `again` (Ctrl+Y): the
    // start put again. True: the key is the line's own.
    bool line_key(bool again);
    void leave();  // another tool or kind: a drag is dropped, a start waits
    void forget(); // another project: it goes too
    // The chosen lines along their wires, while another tool or kind is on.
    void draw_chosen(ImVec2 pos, ImVec2 size);
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] const std::string& status() const noexcept { return line_.empty() ? result_ : line_; }
    void add_tools(mcp::Endpoint& endpoint);
    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);

    // The work itself (the picture, MCP, the tests).
    // A new stretch's settings.
    CatenarySettings next;
    // The masts between two places of the track, `held` left where they are
    // (`but`: the stretch laid again, its own masts not in the way).
    track::CatenaryLaid lay(const track::TrackSpot& from, const track::TrackSpot& to, const CatenarySettings& settings,
                            std::span<const track::CatenarySupport> held = {}, scene::ObjectId but = 0);
    // A stretch made (one step), its name not given worked out of the
    // stations by its ends. None with `error` when it cannot be laid.
    std::optional<ObjectKey> draw(const track::TrackSpot& from, const track::TrackSpot& to, const CatenarySettings& settings, std::string name,
                                  std::string& error);
    // Each one step of the undo: "" or why not. The masts put by hand stay.
    std::string set_ends(const ObjectKey& key, const track::TrackSpot& from, const track::TrackSpot& to);
    std::string set_settings(const ObjectKey& key, const CatenarySettings& settings); // laid again where the masts depend on them
    std::string set_name(const ObjectKey& key, const std::string& name);
    std::string lay_again(const ObjectKey& key);
    // A mast between the ends put by hand: on the rails nearest a point
    // between its neighbours; to a side, so far from the axis; let go: laid
    // again where it belongs.
    std::string move_mast(const ObjectKey& key, std::size_t mast, const glm::dvec3& point);
    std::string set_mast(const ObjectKey& key, std::size_t mast, track::TrackSide side, double away);
    std::string free_mast(const ObjectKey& key, std::size_t mast);
    // The scene's stretch chosen last.
    [[nodiscard]] std::optional<ObjectKey> chosen();
    // What is wrong with a stretch now.
    [[nodiscard]] std::vector<track::CatenaryFault> faults(const ObjectKey& key);

private:
    // What the cursor would make, worked out again when its place changes.
    struct Preview {
        track::TrackSpot from, to;
        CatenarySettings settings;
        std::vector<track::CatenarySupport> held;
        scene::ObjectId but = 0;
        track::CatenaryLaid laid;
        std::vector<track::CatenaryPost> posts;
        std::uint64_t revision = 0;
        double took_ms = 0.0;
        std::chrono::steady_clock::time_point at{};
    };
    // A chosen stretch's mast held by the mouse.
    struct Grab {
        std::size_t mast = 0;
        ImVec2 from{};
        bool dragging = false;
    };
    // A stretch as the picture shows it.
    struct Shown {
        std::uint64_t revision = 0;
        track::CatenaryPosts posts;
        track::CatenaryForm form;
        double length = 0.0;
        std::vector<track::CatenaryFault> faults;
        bool faults_found = false;
    };

    TrackObjectTools& objects_;
    TrackTools& track_;
    std::optional<track::TrackSpot> start_; // a new stretch's
    std::optional<track::TrackSpot> taken_; // the start taken back
    std::optional<Grab> grab_;
    std::optional<Preview> preview_;
    std::map<scene::ObjectId, Shown> shown_;
    std::optional<std::size_t> mast_; // the chosen stretch's mast chosen
    std::optional<ObjectKey> mast_of_;
    std::shared_ptr<const track::TrackWays> ways_;
    std::uint64_t ways_revision_ = ~0ull;
    std::unique_ptr<track::CatenaryGround> ground_;
    std::uint64_t ground_revision_ = ~0ull;
    scene::ObjectId ground_but_ = 0;
    bool has_mouse_ = false;
    std::string line_, result_;

    [[nodiscard]] const std::shared_ptr<const track::TrackWays>& ways();
    [[nodiscard]] const track::CatenaryGround& ground(scene::ObjectId but);
    [[nodiscard]] const Shown& shown(const scene::Object& object);
    const Preview& preview(const track::TrackSpot& from, const track::TrackSpot& to, const CatenarySettings& settings,
                           std::span<const track::CatenarySupport> held, scene::ObjectId but);
    [[nodiscard]] track::TrackCatenary* line_of(const ObjectKey& key, scene::Object** object = nullptr);
    // A mast between the ends put on the rails nearest a point (none: no rails there).
    [[nodiscard]] std::optional<track::CatenarySupport> moved(const ObjectKey& key, std::size_t mast, const glm::dvec3& point);
    std::string edit(const ObjectKey& key, const std::function<void(scene::Object&, track::TrackCatenary&)>& change, const std::string& step);
    // A step on contact lines alone: the built track and the ways stay good.
    void rails_stay(std::uint64_t before);
    bool settings_ui(CatenarySettings& settings);
    void mast_ui(const ObjectKey& key, const track::TrackCatenary& line);
    [[nodiscard]] core::json5::Value describe(const ObjectKey& key, bool details);
};

// Why a stretch was not laid, and what is not as it should be in a laid
// one ("" nothing), in the interface's language.
[[nodiscard]] std::string catenary_problem_text(const track::CatenaryLaid& laid);
[[nodiscard]] std::string catenary_notes_text(const track::CatenaryLaid& laid);

} // namespace openrts::editor
