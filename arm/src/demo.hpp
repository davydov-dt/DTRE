#pragma once

// openrts-arm --demo: the plan's screens (docs/images/signalling) drawn by
// the consoles' real windows (dispatch/) from scenes, JSON5 files beside the
// program (arm/demo: one per sheet, and the station Берёзово's layout).

#include <openrts/diagram/layout.hpp>
#include <openrts/dispatch/console.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace openrts::arm {

struct DemoTab {
    dispatch::StationTab tab;
    std::string picture; // the plan's picture of a view not drawn in ImGui yet
};

struct Scene {
    std::string sheet;   // "01"
    std::string title;   // the caption's title
    std::string caption; // what the sheet shows
    std::string layout;  // the windows' layout: "dsp" or "legend"
    diagram::Layout station;
    dispatch::Console console;
    std::vector<DemoTab> tabs; // the station window's tabs past the first
};

struct SceneResult {
    std::optional<Scene> scene;
    std::string error;
};

// The folder of the scenes: arm-demo beside the program.
[[nodiscard]] std::filesystem::path demo_folder();
// The sheets there ("01", "17"), from the files' names (NN-*.json5).
[[nodiscard]] std::vector<std::string> demo_sheets(const std::filesystem::path& folder);
[[nodiscard]] SceneResult load_scene(const std::filesystem::path& folder, const std::string& sheet);

// One frame of a scene: the menu bar, the caption (when shown), the status
// line, the dock space with the scene's windows (laid out on its first
// frames). Returns false when the window should close.
class DemoView {
public:
    DemoView(Scene scene, dispatch::Fonts fonts, bool caption);
    bool frame(double time, bool still);
    [[nodiscard]] const Scene& scene() const noexcept { return scene_; }

private:
    void lay_out_dsp(unsigned int dockspace);
    void lay_out_legend(unsigned int dockspace);
    float caption_bar();

    Scene scene_;
    dispatch::Fonts fonts_;
    bool caption_ = true;
    int frames_ = 0;
    bool legend_open_ = false;
};

} // namespace openrts::arm
