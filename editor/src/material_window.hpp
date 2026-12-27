#pragma once

// The editor's Materials window (docs/editor.md 3.1, "Materials of their
// own"): the project's shared materials as lit balls, the chosen one's
// properties (the F12 inspector's), the models it lies on; a ball dragged
// onto a model in the Edit picture lays it on the part under the mouse,
// shown there before it is let go. The MCP tools do the same. The files and
// their changes: material_library.hpp. The host (host.cpp) runs it.

#include <openrts/assets/material_preview.hpp>
#include <openrts/assets/model.hpp>
#include <openrts/core/directory_watcher.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>

#include "material_library.hpp"
#include "picture_maker.hpp"

#include <imgui.h>

#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace openrts::project {
struct Project;
}

namespace openrts::editor {

struct MaterialsFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr; // the open one, or none
    World* world = nullptr;                    // its live world (the drop, the undo)
};

class MaterialWindow {
public:
    MaterialWindow() = default;
    ~MaterialWindow();
    MaterialWindow(const MaterialWindow&) = delete;
    MaterialWindow& operator=(const MaterialWindow&) = delete;

    // Once a frame, before the windows.
    void update(const MaterialsFrame& frame);
    void draw_window();
    // In the Edit panel right after its picture (its button the last item):
    // a material dragged over it.
    void draw_in_picture(ImVec2 pos, ImVec2 size);

    void open_window() noexcept { window_open_ = true; }
    [[nodiscard]] bool window_open() const noexcept { return window_open_; }
    // The window with this material chosen (its path in Content/), brought to
    // the front (once: take_shown()).
    void open_material(const std::string& source);
    [[nodiscard]] bool take_shown() noexcept { return std::exchange(show_, false); }
    void add_tools(mcp::Endpoint& endpoint);

private:
    // ---- The list, read on a worker when the project's files change.
    void close_project();
    void relist() noexcept { dirty_ = true; }
    void list_in_background();
    void list_now(); // a tool's
    [[nodiscard]] MaterialItem* find(const std::string& source);
    [[nodiscard]] std::filesystem::path content() const;

    // ---- The changes, each a step of the undo.
    bool run(std::vector<FileChange> changes, const std::string& name);
    bool create(const MaterialPreset& preset);
    void commit_draft(MaterialItem& item);
    bool lay(const std::string& model, const formats::PrimitiveSelector& part, const std::string& material);
    void take_off(const MaterialUse& use);
    void rename(MaterialItem& item, const std::string& name);
    void copy(const MaterialItem& item);
    void remove(const MaterialItem& item);
    void say(std::string text, bool error = false);

    // ---- The window.
    void toolbar();
    void gallery(float height);
    void tile(MaterialItem& item, ImVec2 size, float side);
    void tile_menu(MaterialItem& item);
    void drag_source(const MaterialItem& item);
    void presets(float room);
    void details(MaterialItem& item);
    void main_fields();
    void more_fields();
    void where_used(MaterialItem& item);
    [[nodiscard]] ImTextureID ball(const std::string& slot, const std::string& source, const formats::MaterialPatch& patch, std::uint64_t key,
                                   const std::string& picture, float side, bool first);
    // The picture `key`, or the slot's last one till it is made.
    [[nodiscard]] ImTextureID steady(const std::string& slot, const std::string& key, const PictureMaker::Make& make, bool first);
    [[nodiscard]] ImTextureID image(const ImageItem& item, float side);
    // The properties' items, over the draft (details() writes it when none is
    // held any more).
    void number(const char* label, std::optional<float>& value, float otherwise, float low, float high, const char* format, int flags = 0);
    template <std::size_t N>
    void colour(const char* id, std::optional<std::array<float, N>>& value, float width);
    // A map's place: its picture and name, a click offers the project's
    // images. `picture`: the material's own picture (else a map).
    void slot(const char* id, std::optional<formats::MaterialMap>& map, bool picture, float width);
    void slot_row(const char* label, const char* id, std::optional<formats::MaterialMap>& map);
    [[nodiscard]] static float slot_height();
    void picker(std::optional<formats::MaterialMap>& map, bool picture);
    void take_image(std::optional<formats::MaterialMap>& map, const std::string& source, bool picture);

    // ---- The drop onto a model's part.
    struct Look { // a model as it is drawn
        assets::Model model;
        std::vector<formats::PrimitiveSignature> parts;
        core::VirtualPath file;
    };
    struct Target {
        std::optional<PickedObject> object;
        std::optional<ObjectKey> key;
        core::VirtualPath file; // the model's, in the game's files
        std::string model;      // in Content/; "" not the project's
        std::string why;        // it cannot take a material: why ("" it can)
        std::optional<std::uint32_t> part;
        formats::PrimitiveSelector selector;
    };
    struct Seen { // the part's picture
        std::uint32_t x = 0, y = 0, width = 0, height = 0; // of whole_width x whole_height
        std::uint32_t whole_width = 0, whole_height = 0;
        ImTextureID texture{};
        std::string key;
    };
    void new_drag();
    void over_picture(const std::string& source, float x, float y, bool whole, ImVec2 size);
    void find_target(const PickResult& result);
    void find_part();
    void part_seen(ImVec2 size);
    void draw_seen(ImVec2 pos, ImVec2 size);
    bool let_go(); // false: the part is not known yet
    void held_answer();
    [[nodiscard]] std::optional<glm::mat4> placed(const ObjectKey& key) const;
    [[nodiscard]] std::string target_line() const;

    void tool_edit(const mcp::json5::Value& args, const mcp::Reply& reply);
    void tool_apply(const mcp::json5::Value& args, const mcp::Reply& reply);

    MaterialsFrame frame_;
    bool window_open_ = false, show_ = false;
    float picker_tall_ = 0.0f; // the images of the list open at a map, by the room round it
    bool by_tool_ = false; // a tool's call runs: its steps say so
    std::string project_;  // the open project's folder
    std::unique_ptr<core::detail::DirectoryWatcher> watcher_;
    std::atomic<bool> dirty_{false}, stop_{false};
    std::atomic<std::int64_t> changed_at_{0}; // steady clock, ms
    std::future<MaterialListing> reading_;
    bool outdated_ = false; // the list being read is from before a change made here
    bool listed_ = false;
    MaterialListing listing_;
    std::shared_ptr<MapCache> maps_ = std::make_shared<MapCache>();
    PictureMaker pictures_;
    std::map<std::string, std::string> shown_; // a slot's last picture

    char search_[96]{};
    std::string chosen_;
    // The chosen one as it is being edited: the file is written when the
    // mouse is let go.
    struct Draft {
        std::string source, text;
        formats::MaterialPatch patch;
    } draft_;
    char name_[160]{};
    std::string name_of_;
    bool name_focus_ = false;
    bool scroll_ = false; // the chosen one's tile comes into sight
    char image_search_[96]{};
    std::string message_;
    bool message_error_ = false;
    std::string set_taken_; // said once the draft is written

    std::string dragged_;       // over the picture now
    int over_frame_ = -10;      // the last frame it was there
    float over_x_ = 0.0f, over_y_ = 0.0f;
    bool over_whole_ = false;   // Ctrl: the whole model
    bool asking_ = false;       // a pick not answered yet
    int ask_serial_ = 0;
    bool known_ = false;        // target_ is what the last pick of this drag met
    bool letting_go_ = false;   // let go: laid once the part is known
    std::chrono::steady_clock::time_point let_go_at_{};
    bool laid_ = false;         // how it ended
    Target target_;
    std::shared_ptr<const Look> look_;
    std::future<std::shared_ptr<const Look>> look_read_;
    std::string look_key_, look_wanted_;
    struct PartMade {
        assets::PartPicture picture;
        std::uint32_t whole_width = 0, whole_height = 0;
        std::string key;
    };
    std::future<PartMade> part_made_;
    std::string part_key_;      // the picture wanted now
    std::optional<Seen> seen_;  // the picture there is
    // Laid: its picture stays till the model comes back built.
    std::optional<std::chrono::steady_clock::time_point> laid_at_, built_at_;
    std::uint64_t laid_generation_ = 0;
    glm::mat4 laid_view_{1.0f};
    // A tool's drag instead of the mouse's.
    struct Held {
        std::string source;
        float x = 0.0f, y = 0.0f;
        bool whole = false, drop = false;
        std::chrono::steady_clock::time_point until;
        mcp::Reply reply;
    };
    std::optional<Held> held_;
};

} // namespace openrts::editor
