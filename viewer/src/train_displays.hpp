// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Trains' displays drawn by RmlUi (docs/train-displays.md): a shape's
// `<shape>.openrts` names a display (Display ( ... ), formats::ShapeOverride)
// over one of its images, over a part of one (Rect) or on a plane of its own
// (Plane); each car showing that shape (its body, or its cab) gets the
// document drawn into an image of its own. Over a whole image it is laid
// over the primitives with that image; over a part of one, glowing, and on a
// plane it is drawn on those triangles after the scene (the cab screens'
// path, renderer::ScreenQuadRenderer::set_images); a part lit by the scene
// goes into a copy of the image. Its data model ("model") has the built-in
// variables (Train, Speed, Time, the car's air, the line, the signal, ...)
// and the display's own Values and lists, which the car's DLL sets through
// openRTS's extension of the RTS DLL interface
// (include/openrts/dllhost/openrts_ts.h). In the driven cab the player's
// mouse works its buttons (data-event-click): the events go to the DLL.

#if defined(OPENRTS_HAS_WGPU) && defined(OPENRTS_HAS_RMLUI)
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/display_canvas.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/screen_quads.hpp>
#include <webgpu/webgpu.h>

namespace Rml {
class Context;
}

namespace openrts::viewer {

class RmlRender;

// The built-in variables of a car's displays this frame.
struct DisplayInputs {
    std::string train;          // its train's name (number) as shown
    float speed_kmh = 0.0f;     // the train's, unsigned
    double clock = 0.0;         // the game's time of day, s
    std::uint32_t car = 0;      // its place in the train, 1 first
    std::uint32_t cars = 0;     // the train's cars
    // The car's own.
    std::string car_name;       // its .eng / .wag's Name
    std::string car_kind;       // engine, passenger, freight, tender
    std::uint32_t car_uid = 0;  // its consist entry's UiD
    float pipe = 0.0f, cylinder = 0.0f, auxiliary = 0.0f, main_reservoir = 0.0f; // atm (kgf/cm²)
    std::optional<float> equalising;                                         // atm, an engine's УР
    float line_voltage = 0.0f, line_current = 0.0f;                          // V, A (0: none)
    float gradient = 0.0f;      // ‰, + uphill towards the train's front
    float load_percent = 0.0f;  // how full, 0..100
    float load_mass = 0.0f;     // t
    float doors_left = 0.0f, doors_right = 0.0f; // its passenger doors open, 0..1
    // The train's.
    float limit_kmh = 0.0f;                         // the limit here (0: none)
    float limit_ahead_kmh = 0.0f, limit_ahead_m = 0.0f; // the next other limit and how far
    bool signal = false;                            // a signal ahead
    std::string signal_colour;                      // red, yellow, green, white, "" unknown
    float signal_m = 0.0f, signal_kmh = 0.0f;       // how far, its speed (0: none)
    std::string cab_signal;                         // the locomotive signal: К, КЖ, Б, Ж, З; "" out
    std::int32_t cab_signal_code = 8;               // Cabin::Signal.Aspect[0], 8 none
    std::string station;                            // the next station or siding
    float station_m = 0.0f;
    std::optional<double> ordinate;                 // km along the line
};

// A value of a display's variable: a number, a text or a yes / no.
struct DisplayValue {
    bool number = false;
    double figure = 0.0;
    std::string text;
    bool boolean = false; // a yes / no (figure 0 or 1)
};

// A display drawn on triangles of the scene (a plane of its own, or a part
// of an image at its own light): positions in the shape's coordinates, as
// drawn this frame (the caller places them in the scene).
struct DisplaySurface {
    WGPUTextureView view = nullptr;
    std::vector<renderer::ScreenImageVertex> vertices;
    bool glow = true; // false: lit by the scene (the caller tints it)
};

// How a shape is drawn this frame for its displays: its nodes' poses (the
// cab's switches, a door), the triangles laid on the scene (none: such
// displays are not drawn), whether the player's mouse may work them (the
// driven cab).
struct DisplayPlacing {
    std::span<const renderer::NodeAdjustment> adjustments;
    std::vector<DisplaySurface>* surfaces = nullptr;
    bool clickable = false;
};

// The mouse over a display (TrainDisplays::pick).
struct DisplayHit {
    std::string instance;       // the display's copy
    std::string display;        // its name as declared
    float distance = 0.0f;      // along the ray, m
    float x = 0.0f, y = 0.0f;   // in the document's pixels
};

// A display's event a player's click raised (data-event-click="name(...)"),
// for the car's DLL (OpenRTS_NextDisplayEvent).
struct DisplayEvent {
    std::uint32_t car = 0;  // the car whose display it is (its key)
    std::string display;    // its name, lower case
    std::string event;      // the handler's name in the document
    std::string value;      // its first argument as text ("" none)
    double number = 0.0;    // its first argument as a number (0 none)
};

class TrainDisplays {
public:
    TrainDisplays(WGPUDevice device, const core::Vfs& vfs);
    ~TrainDisplays();
    TrainDisplays(const TrainDisplays&) = delete;
    TrainDisplays& operator=(const TrainDisplays&) = delete;

    [[nodiscard]] bool ready() const noexcept;

    // The shape names displays (its `.openrts` read the first time).
    [[nodiscard]] bool has_displays(const core::VirtualPath& shape);
    // Car `car` draws `model` (made from `shape`) this frame, its body or its
    // cab: its displays over whole images as overrides of their primitives
    // (added to `out`), the others on triangles (placing.surfaces).
    void add_overrides(std::uint32_t car, const core::VirtualPath& shape, const renderer::RenderModel& model, const DisplayInputs& inputs,
                       renderer::ModelRenderer& renderer, std::vector<renderer::TextureOverride>& out, const DisplayPlacing& placing = {});
    // A DLL's value for the variable `key` of car `car`'s displays named
    // `display` (case not minded), kept till changed.
    void set_value(std::uint32_t car, std::string_view display, std::string_view key, DisplayValue value);
    // A DLL's list `list` (data-for): its length, or an item's field
    // (`field` empty: the item itself), the list longer as needed.
    void set_list_size(std::uint32_t car, std::string_view display, std::string_view list, std::size_t size);
    void set_list_value(std::uint32_t car, std::string_view display, std::string_view list, std::size_t index, std::string_view field,
                        DisplayValue value);
    // A DLL's drawing on car `car`'s displays named `display`
    // (OpenRTS_CanvasBegin ... End), kept till it draws anew.
    void set_canvas(std::uint32_t car, std::string_view display, std::vector<formats::CanvasCommand> commands);
    // The car is gone: its displays and values.
    void forget(std::uint32_t car);
    // Before the frame's main pass: the documents due drawn into their images.
    void render(WGPUCommandEncoder encoder);

    // The player's mouse: the display under the ray (the shape's
    // coordinates) of car `car`'s clickable displays drawn last frame, the
    // nearest, within `reach` m.
    [[nodiscard]] std::optional<DisplayHit> pick(std::uint32_t car, const core::VirtualPath& shape, const glm::vec3& origin,
                                                 const glm::vec3& direction, float reach);
    // The mouse moved over `hit` (none: off every display): its document's
    // hover. Answers whether a press there would work a button of it.
    bool hover(const std::optional<DisplayHit>& hit);
    // The button pressed and let go over the display hovered last.
    void press();
    void release();
    // --capture-display-click: a click at (x, y) of car `car`'s display
    // `display` (case not minded), as the mouse would; false: not there.
    bool click(std::uint32_t car, std::string_view display, float x, float y);
    // The events the clicks raised since the last call.
    [[nodiscard]] std::vector<DisplayEvent> take_events();

    // Every display read anew (its `.openrts`, document, style sheets,
    // pictures), for their authors.
    void reload();
    // Watched: their files read again once a second, a change reloads them.
    void set_watch(bool on) noexcept;
    [[nodiscard]] bool watching() const noexcept;

    // Displays alive and drawn in the last render(), for the panel.
    [[nodiscard]] std::size_t alive() const noexcept;
    [[nodiscard]] std::size_t drawn() const noexcept;

    // The script mods' documents (mod_ui.cpp) share this RmlUi: their files
    // and pictures ("~mods/<n>/...", and /openrts/... of the game's own) read
    // by `files` first; their screens laid over the images of each car's
    // shape by `screens` (every car's shape asked while `any_screens`).
    // render() draws what they recorded into their images with the displays'.
    using ModFiles = std::function<std::optional<std::string>(const std::string& path)>;
    using ModScreens = std::function<void(std::uint32_t car, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                                          std::vector<renderer::TextureOverride>& out)>;
    void set_mod_hooks(ModFiles files, ModScreens screens, std::function<bool()> any_screens);
    // The script mods' targets over the images of their world objects'
    // models (render.Target's ShowOn): ModObjectsView asks for each object.
    using ModObjectScreens = std::function<void(std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                                                std::vector<renderer::TextureOverride>& out)>;
    void set_mod_object_screens(ModObjectScreens screens);
    void mod_object_overrides(std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                              std::vector<renderer::TextureOverride>& out);
    // A script mod's drawing by code (Draw) over what `context` drew, its
    // (0, 0) at (x, y) of the context, its images read from `folder`
    // ("~mods/<n>/client/"); the commands drawn.
    static std::size_t draw_mod_canvas(Rml::Context& context, std::span<const formats::CanvasCommand> commands, float x, float y,
                                       float width, float height, const std::string& folder);
    [[nodiscard]] RmlRender* rml_render() noexcept;
    // Its own number: another TrainDisplays is another RmlUi (the mods' documents made anew in it).
    [[nodiscard]] std::uint64_t generation() const noexcept;
    // The number of the one alive and ready (0: none): what was made in another is gone.
    [[nodiscard]] static std::uint64_t live_generation() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
#endif
