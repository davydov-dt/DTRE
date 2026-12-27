// The map editor's shared materials (docs/editor.md 3.1, "Materials of their
// own"): what the project has and on which parts each lies, a set of maps
// known by its names, a material made, changed, renamed, deleted, laid on a
// part and taken off, each a step back and forth byte for byte; its window
// drawn without a graphics card and its MCP tools.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/text.hpp>

#include "material_library.hpp"
#include "material_window.hpp"
#include "test_temp.hpp"

using namespace openrts;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

std::string png(const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) {
    std::vector<std::uint8_t> pixels;
    for (int i = 0; i < 16; ++i)
        for (const auto c : {r, g, b, std::uint8_t{255}}) pixels.push_back(c);
    return formats::encode_png(4, 4, pixels);
}

// Everything in a folder: the files' names and their bytes.
std::map<std::string, std::string> all_of(const fs::path& folder) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
        if (!entry.is_regular_file()) continue;
        const auto name = entry.path().lexically_relative(folder).generic_u8string();
        out[std::string(name.begin(), name.end())] = editor::read_text(entry.path()).value_or("");
    }
    return out;
}

constexpr const char* steel_text = "// The bogies' steel.\n{\n  format: \"openrts-material/1\",\n  base_color: \"steel.png\", // a photo\n  metallic: 1,\n  roughness: 0.35,\n}\n";
constexpr const char* wagon_text = "{\n  format: \"openrts-shape-material/1\",\n  primitives: [\n"
                                   "    // the frame\n"
                                   "    { match: { name: \"frame\" }, material: \"../../Materials/steel.material.json5\", roughness: 0.5 },\n"
                                   "    { match: { name: \"body\" }, metallic: 0 },\n"
                                   "    { match: { image: \"wheel.png\" }, material: \"../../materials/STEEL.material.json5\" },\n"
                                   "  ],\n}\n";

void fill(const fs::path& content) {
    write(content / "Materials" / "steel.material.json5", steel_text);
    write(content / "Materials" / "steel.png", png(120, 122, 125));
    write(content / "Materials" / "broken.material.json5", "{ format: ");
    write(content / "Textures" / "rust_Color.png", png(140, 60, 20));
    write(content / "Textures" / "rust_NormalDX.png", png(128, 128, 255));
    write(content / "Textures" / "rust_NormalGL.png", png(128, 128, 255));
    write(content / "Textures" / "rust_Roughness.png", png(200, 200, 200));
    write(content / "Textures" / "rust_Metalness.png", png(0, 0, 0));
    write(content / "Textures" / "rust_AmbientOcclusion.png", png(255, 255, 255));
    write(content / "Textures" / "metal.png", png(90, 90, 90));
    write(content / "Models" / "wagon" / "door.png", png(10, 90, 20));
    write(content / "Models" / "wagon" / "door.material.json5", "{ format: \"openrts-material/1\", roughness: 0.6 }\n");
    write(content / "Models" / "wagon" / "wagon.glb.material.json5", wagon_text);
    write(content / "Models" / "wagon" / "wagon.glb", "not read here");
}

const editor::MaterialItem* item_of(const editor::MaterialListing& listing, const std::string& name) {
    for (const auto& item : listing.items)
        if (item.name == name) return &item;
    return nullptr;
}

void listing_checks(const fs::path& content) {
    const auto listing = editor::read_materials(content);
    std::string names;
    for (const auto& item : listing.items) names += item.name + " ";
    check(names == "broken steel door ", "Materials/ first, then the others, by name: " + names);
    const auto* steel = item_of(listing, "steel");
    if (!steel) return check(false, "the steel is there");
    check(steel->source == "Materials/steel.material.json5" && steel->error.empty() && steel->patch.metallic == 1.0f && steel->picture.empty(), "the steel reads");
    check(steel->uses.size() == 2 && steel->uses[0].model == "Models/wagon/wagon.glb" && steel->uses[0].part.name == "frame" && steel->uses[1].part.image == "wheel.png",
          "it lies on two parts of the wagon (letters' case aside)");
    check(item_of(listing, "broken") && !item_of(listing, "broken")->error.empty(), "a broken one says why");
    const auto* door = item_of(listing, "door");
    check(door && door->picture == "Models/wagon/door.png", "a texture's own material knows its texture");
    check(listing.images.size() == 9 && listing.images[0].source == "Materials/steel.png" && listing.images[1].source.starts_with("Textures/")
              && listing.images.back().source == "Models/wagon/door.png",
          "the images: Materials/, Textures/, the others: " + std::to_string(listing.images.size()));
    // A map repainted: another look, another key.
    std::error_code ec;
    fs::last_write_time(content / "Materials" / "steel.png", fs::last_write_time(content / "Materials" / "steel.png") + std::chrono::seconds(5), ec);
    const auto again = editor::read_materials(content);
    check(item_of(again, "steel") && item_of(again, "steel")->key != steel->key && item_of(again, "door")->key == door->key, "a map changed: its material's key only");
    std::atomic<bool> stop{true};
    check(editor::read_materials(content, &stop).items.empty(), "stopped: nothing");
    check(editor::read_materials(content / "nowhere").items.empty(), "no folder: nothing");

    // The maps for its ball.
    editor::MapCache maps;
    const auto preview = editor::read_preview(content, steel->source, steel->patch, maps);
    check(static_cast<bool>(preview.base) && preview.base.width == 4 && !preview.own_picture, "its map is read for the ball");
    check(!maps.get(content / "Materials" / "none.png"), "a map that is not there: none");
}

void set_checks(const fs::path& content) {
    auto images = editor::read_materials(content).images;
    const auto set = editor::map_set("Textures/rust_Color.png", images);
    check(set.size() == 5 && set.base_color == "Textures/rust_Color.png" && set.normal == "Textures/rust_NormalGL.png" && set.normal_y == formats::NormalY::up
              && set.roughness == "Textures/rust_Roughness.png" && set.metallic == "Textures/rust_Metalness.png" && set.ao == "Textures/rust_AmbientOcclusion.png",
          "a set known by its names: " + std::to_string(set.size()));
    formats::MaterialPatch patch;
    patch.base_color = formats::MaterialMap{.path = "../Textures/rust_Color.png"};
    patch.roughness = 0.3f;
    check(editor::take_map_set(patch, set, "Materials/new.material.json5") == 4, "four more maps taken");
    check(patch.roughness_map && patch.roughness_map->path == "../Textures/rust_Roughness.png" && patch.roughness == 1.0f && patch.ao_map && patch.normal
              && patch.base_color->path == "../Textures/rust_Color.png",
          "by their paths from the material, as they are");
    std::erase_if(images, [](const auto& image) { return image.source == "Textures/rust_NormalGL.png"; });
    const auto direct = editor::map_set("Textures/rust_Color.png", images);
    check(direct.normal == "Textures/rust_NormalDX.png" && direct.normal_y == formats::NormalY::down, "only DirectX's relief: its green is down");
    check(editor::map_set("Textures/metal.png", images).size() == 0, "a name alone is no set");
    // One picture of three channels, words with spaces, a size at the end.
    const std::vector<editor::ImageItem> packed{{"T/metal_plate_arm_2k.png"}, {"T/metal_plate_diff_2k.png"}, {"T/metal_plate_nor_gl_2k.png"}, {"T/metal_plate_disp_2k.png"},
                                                {"T/plate_diff_2k.png"}, {"U/metal_plate_ao_2k.png"}};
    const auto plate = editor::map_set("T/metal_plate_diff_2k.png", packed);
    check(plate.orm == "T/metal_plate_arm_2k.png" && plate.normal == "T/metal_plate_nor_gl_2k.png" && plate.height == "T/metal_plate_disp_2k.png" && plate.ao.empty(),
          "a set with one map of three");
    formats::MaterialPatch bare;
    check(editor::take_map_set(bare, plate, "T/plate.material.json5") == 3 && bare.orm && bare.orm->path == "metal_plate_arm_2k.png" && !bare.height && bare.metallic == 1.0f,
          "the height is left to be asked for");
    check(editor::map_set("T/metal_plate.png", {{"T/metal_plate.png"}, {"T/metal_plate_n.png"}, {"T/metal_plate_normal.png"}}).normal == "T/metal_plate_normal.png",
          "a picture without a role's word is the colour");
}

void change_checks(const fs::path& content) {
    editor::UndoStack undo;
    std::string said;
    const auto make = [&](std::vector<editor::FileChange> changes) {
        std::string error;
        const bool made = editor::apply_changes(changes, false, error);
        check(made, "made: " + error);
        undo.push(editor::change_step("a step", std::move(changes), [&](const std::string& why) { said = why; }));
    };
    const auto before = all_of(content);

    // A new one, a second of the same name beside it.
    const auto& paint = editor::material_presets().front();
    std::string source, second;
    auto made = editor::new_material(content, "Краска", paint.patch, source);
    check(made && source == "Materials/Краска.material.json5", "a new one in Materials/: " + source);
    make({*made});
    auto twin = editor::new_material(content, "Краска", paint.patch, second);
    check(twin && second == "Materials/Краска 2.material.json5", "the second one: " + second);
    auto listing = editor::read_materials(content);
    const auto* item = item_of(listing, "Краска");
    check(item && item->error.empty() && item->patch == paint.patch, "it reads back as it was made");
    check(undo.undo() && said.empty() && all_of(content) == before, "undone: as before");
    check(undo.redo() && said.empty() && item_of(editor::read_materials(content), "Краска"), "made again");

    // Its numbers changed in the text's places, its comments kept.
    listing = editor::read_materials(content);
    const auto steel = *item_of(listing, "steel");
    auto patch = steel.patch;
    std::string error;
    check(!editor::edit_change(content, steel, patch, error) && error.empty(), "the same numbers: nothing to write");
    patch.roughness = 0.5f;
    const auto edited = editor::edit_change(content, steel, patch, error);
    check(edited && edited->after && edited->after->find("roughness: 0.5") != std::string::npos && edited->after->starts_with("// The bogies' steel.")
              && edited->after->find("// a photo") != std::string::npos,
          "changed in its place: " + (edited ? edited->after.value_or("") : error));
    make({*edited});
    check(undo.undo() && editor::read_text(content / "Materials" / "steel.material.json5") == steel_text, "undone: byte for byte");

    // Renamed: the models naming it follow.
    listing = editor::read_materials(content);
    const auto was = all_of(content);
    auto renamed = editor::rename_change(content, *item_of(listing, "steel"), "Сталь", source, error);
    check(error.empty() && renamed.size() == 3 && source == "Materials/Сталь.material.json5", "its file, its old name, the wagon's list: " + std::to_string(renamed.size()) + error);
    make(std::move(renamed));
    listing = editor::read_materials(content);
    check(item_of(listing, "Сталь") && !item_of(listing, "steel") && item_of(listing, "Сталь")->uses.size() == 2, "it lies where it lay");
    const auto wagon = editor::read_text(content / "Models" / "wagon" / "wagon.glb.material.json5").value_or("");
    check(wagon.find("// the frame") != std::string::npos && wagon.find("roughness: 0.5") != std::string::npos && wagon.find("steel") == std::string::npos,
          "the wagon's list as it was but for the name: " + wagon);
    check(undo.undo() && said.empty() && all_of(content) == was, "undone: byte for byte");
    check(undo.redo() && undo.undo() && all_of(content) == was, "back and forth once more");
    for (const char* bad : {"a/b", "", "  ", "x:y", "what?"}) {
        error.clear();
        check(editor::rename_change(content, *item_of(editor::read_materials(content), "steel"), bad, source, error).empty() && !error.empty(), std::string("no such name: ") + bad);
    }
    error.clear();
    check(editor::rename_change(content, *item_of(editor::read_materials(content), "steel"), "broken", source, error).empty() && !error.empty(), "a name that is taken");

    // Deleted: taken off the parts, the rest of the list as it was.
    error.clear();
    auto gone = editor::delete_change(content, *item_of(editor::read_materials(content), "steel"), error);
    check(error.empty() && gone.size() == 2, "its file and the wagon's list");
    make(std::move(gone));
    const auto left = editor::read_text(content / "Models" / "wagon" / "wagon.glb.material.json5").value_or("");
    check(!fs::exists(content / "Materials" / "steel.material.json5") && left.find("steel") == std::string::npos && left.find("STEEL") == std::string::npos
              && left.find("{ match: { name: \"body\" }, metallic: 0 }") != std::string::npos,
          "gone from both: " + left);
    check(undo.undo() && all_of(content) == was, "undone: byte for byte");

    // Laid on a part of a model without a file of materials, over another
    // one, on the whole model, taken off.
    write(content / "Models" / "hut.obj", "o hut\n");
    const auto clean = all_of(content);
    const formats::PrimitiveSelector roof{.name = std::string("roof")};
    const auto lay = [&](const formats::PrimitiveSelector& part, const std::string& material) {
        error.clear();
        const auto change = editor::assign_change(content, "Models/hut.obj", part, material, error);
        check(change.has_value(), "laid: " + error);
        if (change) make({*change});
    };
    const auto lying = [&] {
        std::string out;
        for (const auto& each : editor::read_materials(content).items)
            for (const auto& use : each.uses)
                if (use.model == "Models/hut.obj") out += each.name + ":" + (use.part.all ? "all" : use.part.name.value_or("?")) + " ";
        return out;
    };
    lay(roof, "Materials/steel.material.json5");
    check(lying() == "steel:roof ", "on the roof: " + lying());
    lay(roof, "Materials/Краска.material.json5");
    check(lying() == "Краска:roof ", "another one instead of it: " + lying());
    lay({.all = true}, "Materials/steel.material.json5");
    check(lying() == "steel:all Краска:roof " || lying() == "Краска:roof steel:all ", "one for the whole model, the roof's own over it: " + lying());
    lay({.all = true}, "");
    check(lying() == "Краска:roof ", "taken off: " + lying());
    check(!editor::assign_change(content, "Models/hut.obj", {.all = true}, "", error) && error.empty(), "nothing to take off");
    for (int i = 0; i < 4; ++i) check(undo.undo() && said.empty(), "undone: " + said);
    check(all_of(content) == clean, "no file left behind");

    // Changed by another program meanwhile: said, nothing written over it.
    listing = editor::read_materials(content);
    patch = item_of(listing, "steel")->patch;
    patch.metallic = 0.5f;
    make({*editor::edit_change(content, *item_of(listing, "steel"), patch, error)});
    write(content / "Materials" / "steel.material.json5", "{ format: \"openrts-material/1\", roughness: 0.9 }\n");
    check(undo.undo() && !said.empty() && editor::read_text(content / "Materials" / "steel.material.json5") == "{ format: \"openrts-material/1\", roughness: 0.9 }\n",
          "changed elsewhere: left alone, and said");
    // None of several when one cannot be.
    error.clear();
    const auto now = all_of(content);
    check(!editor::apply_changes({{.file = content / "Materials" / "x.txt", .after = "x"}, {.file = content / "Materials" / "steel.material.json5", .before = "other", .after = "y"}},
                                 false, error)
              && !error.empty() && all_of(content) == now,
          "all of them or none");
    write(content / "Materials" / "steel.material.json5", steel_text);
}

void preset_checks() {
    ui::set_ui_language(ui::UiLanguage::russian);
    std::set<std::string> names;
    for (const auto& preset : editor::material_presets()) {
        const std::string name = ui::tr(preset.name);
        check(name != preset.name && names.insert(name).second, std::string("in Russian, each its own: ") + preset.name);
        const auto text = formats::write_material(preset.patch, "test");
        const auto read = formats::parse_material(text, "x.material.json5", true);
        check(read.ok() && read.warnings.empty() && read.patch == preset.patch, std::string("written and read back: ") + preset.name);
    }
    check(names.size() == 14, "fourteen to begin with: " + std::to_string(names.size()));
    check(editor::part_label({.all = true}) == ui::tr("the whole model") && editor::part_label({.name = std::string("roof")}) == "roof"
              && editor::part_label({.image = std::string("a.png"), .matrix = std::string("DOOR_A")}) == "DOOR_A, a.png",
          "a part in a line");
}

// ---- The window, without a graphics card ------------------------------------

std::string call_tool(mcp::Endpoint& endpoint, const std::string& name, const std::string& arguments, bool& error) {
    mcp::HttpRequest request{.method = "POST", .target = "/mcp",
                             .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + name + R"(","arguments":)" + arguments + "}}"};
    request.headers.emplace_back("Content-Type", "application/json");
    request.headers.emplace_back("Authorization", "Bearer t");
    const auto response = endpoint.handle(request);
    const auto parsed = core::json5::parse(response.body);
    const auto* result = parsed.ok() ? parsed.value->find("result") : nullptr;
    error = !result || (result->find("isError") && result->find("isError")->boolean);
    const auto* content = result ? result->find("content") : nullptr;
    const auto* text = content && content->is_array() && !content->items.empty() ? content->items[0].find("text") : nullptr;
    return text && text->is_string() ? text->string : response.body;
}

struct Screen {
    editor::MaterialWindow window;
    editor::World world;
    editor::FrameState state;
    editor::Bridge bridge;
    std::map<std::string, ImTextureID> card; // the pictures put on it
    std::optional<project::Project> project;
    ImVec2 size{1280.0f, 720.0f};

    Screen() {
        bridge.picture = [this](const std::string& key, const std::uint32_t width, const std::uint32_t height, const std::vector<std::uint8_t>& rgba) {
            if (!rgba.empty() && !card.contains(key)) {
                check(rgba.size() == std::size_t{width} * height * 4, "a picture's pixels");
                card[key] = static_cast<ImTextureID>(card.size() + 100);
            }
            const auto it = card.find(key);
            return it == card.end() ? ImTextureID{} : it->second;
        };
    }
    void frame() {
        auto& io = ImGui::GetIO();
        io.DisplaySize = size;
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        window.update({.frame = &state, .bridge = &bridge, .project = project ? &*project : nullptr, .world = &world});
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        // (The window says its own first size itself: this one it is given by its name.)
        ImGui::SetWindowSize("###editor_materials", {(std::min)(size.x, 900.0f), size.y});
        window.draw_window();
        ImGui::Render();
    }
    void frames(const int count) {
        for (int i = 0; i < count; ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    // Till the list has been read and every ball asked for is made.
    void settle() {
        std::size_t seen = card.size();
        int still = 0;
        for (int i = 0; i < 4000 && still < 60; ++i) {
            frames(1);
            still = card.size() == seen ? still + 1 : 0;
            seen = card.size();
        }
    }
};

void window_checks(const fs::path& work, const fs::path& content) {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    {
        Screen screen;
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        screen.window.add_tools(endpoint);
        bool failed = false;
        call_tool(endpoint, "materials_list", "{}", failed);
        check(failed, "no project: said");
        screen.window.open_window();
        screen.frames(3); // "No project is open"

        std::string error;
        screen.project = project::create_project(work / "project", "Materials", "materials_test", error);
        if (!screen.project) return check(false, "the project: " + error);
        const auto place = screen.project->content();
        std::error_code ec;
        fs::create_directories(place, ec);
        // Empty: what to begin with, a ball for each.
        screen.settle();
        check(screen.card.size() >= editor::material_presets().size(), "the empty window's balls: " + std::to_string(screen.card.size()));

        // A preset pressed: the material is there, and undone.
        const auto press = [&](const ImVec2 at) {
            io.AddMousePosEvent(at.x, at.y);
            screen.frames(2);
            io.AddMouseButtonEvent(0, true);
            screen.frames(2);
            io.AddMouseButtonEvent(0, false);
            screen.frames(2);
        };
        press({60.0f, 170.0f});
        screen.settle();
        auto listing = editor::read_materials(place);
        check(listing.items.size() == 1 && screen.world.undo().size() == 1, "a click makes the first one: " + std::to_string(listing.items.size()));
        check(screen.world.undo().undo() && editor::read_materials(place).items.empty(), "and it is undone");
        io.AddMousePosEvent(-100.0f, -100.0f);
        screen.settle();

        // Full: the project's own.
        for (const auto& [name, bytes] : all_of(content)) write(place / fs::path(std::u8string(name.begin(), name.end())), bytes);
        const auto listed = call_tool(endpoint, "materials_list", "{}", failed);
        check(!failed && listed.find("Materials/steel.material.json5") != std::string::npos && listed.find("wagon.glb") != std::string::npos, "materials_list: " + listed);
        screen.window.open_material("Materials/steel.material.json5");
        check(screen.window.take_shown() && !screen.window.take_shown(), "brought to the front once");
        for (const ImVec2 size : {ImVec2{1280.0f, 720.0f}, ImVec2{2560.0f, 1440.0f}, ImVec2{420.0f, 700.0f}, ImVec2{120.0f, 90.0f}}) {
            screen.size = size;
            screen.settle();
        }
        screen.size = {1280.0f, 720.0f};

        // The tools: one step each.
        const auto steps = screen.world.undo().size();
        auto answer = call_tool(endpoint, "material_edit", R"({"file":"Materials/steel.material.json5","fields":{"roughness":0.62,"normal":"steel_n.png"},"remove":["metallic"]})", failed);
        const auto text = editor::read_text(place / "Materials" / "steel.material.json5").value_or("");
        check(!failed && text.find("roughness: 0.62") != std::string::npos && text.find("steel_n.png") != std::string::npos && text.find("metallic") == std::string::npos
                  && text.find("// a photo") != std::string::npos,
              "material_edit: " + answer + text);
        check(screen.world.undo().size() == steps + 1 && screen.world.undo().undo_name().starts_with("MCP: "), "one step: " + screen.world.undo().undo_name());
        call_tool(endpoint, "material_edit", R"({"file":"Materials/steel.material.json5","fields":{"roughness":7}})", failed);
        check(failed, "a number that cannot be: refused");
        call_tool(endpoint, "material_edit", R"({"file":"nothing","fields":{"roughness":0.1}})", failed);
        check(failed, "no such file: refused");
        answer = call_tool(endpoint, "material_edit", R"({"file":"roof tin","create":true,"fields":{"metallic":1,"roughness":0.4,"base_color_factor":[0.5,0.5,0.5,1]}})", failed);
        check(!failed && fs::exists(place / "Materials" / "roof tin.material.json5"), "made: " + answer);
        answer = call_tool(endpoint, "material_edit", R"({"file":"Materials/roof tin.material.json5","name":"жесть"})", failed);
        check(!failed && fs::exists(place / "Materials" / u8"жесть.material.json5") && !fs::exists(place / "Materials" / "roof tin.material.json5"), "renamed: " + answer);
        answer = call_tool(endpoint, "material_apply", R"({"model":"Models/wagon/wagon.glb","file":"Materials/жесть.material.json5","whole":true})", failed);
        check(!failed, "laid on the whole model: " + answer);
        answer = call_tool(endpoint, "material_read", R"({"file":"Materials/жесть.material.json5","show":true})", failed);
        check(!failed && answer.find("\"all\"") != std::string::npos, "it lies there: " + answer);
        screen.settle();
        call_tool(endpoint, "material_apply", R"({"model":"Models/none.glb","file":"Materials/жесть.material.json5","whole":true})", failed);
        check(failed, "no such model: refused");
        call_tool(endpoint, "material_edit", R"({"file":"Materials/жесть.material.json5","delete":true})", failed);
        check(!failed && !fs::exists(place / "Materials" / u8"жесть.material.json5"), "deleted");
        while (screen.world.undo().size() > steps) check(screen.world.undo().undo(), "undone");
        check(editor::read_text(place / "Materials" / "steel.material.json5") == steel_text && editor::read_text(place / "Models" / "wagon" / "wagon.glb.material.json5") == wagon_text
                  && !fs::exists(place / "Materials" / "roof tin.material.json5"),
              "all of it undone: byte for byte");

        // A slider dragged: written once the mouse is let go.
        screen.window.open_material("Materials/steel.material.json5");
        screen.settle();
        const auto before = screen.world.undo().size();
        std::optional<ImVec2> slider;
        std::string pressed; // what was under the mouse, for a failure
        for (float y = 60.0f; y < screen.size.y - 20.0f && !slider; y += 5.0f) {
            io.AddMousePosEvent(700.0f, y);
            screen.frame();
            const auto* window = ImGui::GetCurrentContext()->HoveredWindow;
            if (!window || std::string(window->Name).find("##material") == std::string::npos) continue;
            const auto hovered = ImGui::GetCurrentContext()->HoveredId;
            if (hovered == 0) continue;
            io.AddMouseButtonEvent(0, true);
            screen.frames(2);
            const auto active = ImGui::GetCurrentContext()->ActiveId;
            const bool slides = active != 0 && active == hovered;
            pressed += " " + std::to_string(static_cast<int>(y)) + (slides ? "+" : "-");
            io.AddMousePosEvent(860.0f, y);
            screen.frames(2);
            if (slides && editor::read_text(place / "Materials" / "steel.material.json5") != steel_text) check(false, "written while the mouse is down");
            io.AddMouseButtonEvent(0, false);
            screen.frames(3);
            if (screen.world.undo().size() > before) slider = ImVec2{700.0f, y};
            if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
                ImGui::ClosePopupsExceptModals();
                screen.frames(2);
            }
        }
        check(slider.has_value() && screen.world.undo().size() == before + 1,
              "a slider moved: one step, not " + std::to_string(screen.world.undo().size() - before) + ", at" + pressed);
        if (slider) {
            check(editor::read_text(place / "Materials" / "steel.material.json5") != steel_text, "in the file");
            check(screen.world.undo().undo() && editor::read_text(place / "Materials" / "steel.material.json5") == steel_text, "and undone");
        }
        screen.settle();
        // The project closed with the window open.
        screen.project.reset();
        screen.frames(3);
    }
    ImGui::DestroyContext();
}

} // namespace

int main() {
    const auto work = tests::test_temp_folder("openrts-editor-materials");
    std::error_code ec;
    fs::remove_all(work, ec);
    const auto content = work / "content";
    fill(content);
    listing_checks(content);
    set_checks(content);
    change_checks(content);
    preset_checks();
    {
        // The window's own, as it was at first.
        const auto fresh = work / "fresh";
        fill(fresh);
        window_checks(work, fresh);
    }
    fs::remove_all(work, ec);
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "the editor's materials: ok\n";
    return 0;
}
