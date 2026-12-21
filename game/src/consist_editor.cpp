#include "consist_editor.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <future>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_internal.h>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/ui/fonts.hpp>

#include "camera.hpp"
#include "ui_dialog.hpp"
#include "viewer_scene.hpp"

namespace openrts::game {

namespace {

constexpr ImU32 colour(const int r, const int g, const int b, const int a = 255) {
    return IM_COL32(r, g, b, a);
}
constexpr ImU32 white = colour(245, 247, 250);
constexpr ImU32 grey = colour(158, 164, 176);
constexpr ImU32 dim = colour(116, 122, 134);
constexpr ImU32 accent = colour(245, 247, 250);
constexpr ImU32 panel = colour(23, 24, 28, 242);
constexpr ImU32 panel_line = colour(255, 255, 255, 22);
constexpr ImU32 row_hover = colour(38, 40, 46, 255);
constexpr ImU32 danger = colour(255, 112, 112);
constexpr ImU32 good = colour(126, 214, 148);

constexpr float editor_edge = 24.0f;
constexpr float editor_panel_top = 108.0f;
constexpr float editor_left_width = 360.0f;
constexpr float editor_right_width = 424.0f;
constexpr float editor_centre_x = 400.0f;
constexpr float editor_centre_gap = 16.0f;
constexpr float editor_properties_height = 156.0f;
constexpr float editor_bottom_height = 186.0f;
const glm::vec3 consist_centre{0.0f, 2.0f, 0.0f};

struct PreviewRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

[[nodiscard]] PreviewRect preview_rect(const ImVec2 display) {
    return {editor_centre_x,
            editor_panel_top + editor_properties_height,
            display.x - editor_right_width - editor_edge - editor_centre_gap,
            display.y - editor_bottom_height - editor_edge};
}

[[nodiscard]] float camera_fov(const viewer::ViewerCamera& camera) {
    return camera.frame_fov > 0.01f ? camera.frame_fov : glm::radians(48.7f);
}

std::string lower(const std::string_view text) { return core::fold_case(text); }

bool has_extension(const std::string_view name, const std::string_view extension) {
    if (name.size() < extension.size()) return false;
    return lower(name.substr(name.size() - extension.size())) == extension;
}

void text_at(ImDrawList* draw, ImFont* font, const float size, const ImVec2 at, const ImU32 colour_, const std::string_view text) {
    draw->AddText(font, size, at, colour_, text.data(), text.data() + text.size());
}

ImVec2 text_size(ImFont* font, const float size, const std::string_view text) {
    return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(), text.data() + text.size());
}

// The menu's dropdown: one rounded frame with a thin chevron.
[[nodiscard]] bool begin_menu_combo(const char* label, const char* preview) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::CalcItemWidth();
    const float height = ImGui::GetFrameHeight();
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool open = ImGui::BeginCombo(label, "", ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_CustomPreview);
    const bool hot = ImGui::IsItemHovered();
    const ImVec2 min = pos;
    const ImVec2 max{pos.x + width, pos.y + height};
    const float font_size = ImGui::GetFontSize();
    const float arrow_room = font_size * 0.9f;
    const float arrow_x = max.x - style.FramePadding.x - arrow_room * 0.5f;
    const float arrow_y = (min.y + max.y) * 0.5f;
    const float half = font_size * 0.22f;
    const float depth = font_size * 0.16f;
    const ImU32 text_colour = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 arrow_colour = ImGui::GetColorU32(ImGuiCol_Text, open || hot ? 1.0f : 0.65f);
    if (preview && preview[0] != '\0') {
        const float text_x = min.x + style.FramePadding.x;
        const float clip_right = arrow_x - half - style.FramePadding.x * 0.5f;
        draw->PushClipRect({text_x, min.y}, {clip_right, max.y}, true);
        draw->AddText(ImGui::GetFont(), font_size, {text_x, min.y + style.FramePadding.y}, text_colour, preview);
        draw->PopClipRect();
    }
    const ImVec2 points[3] = {{arrow_x - half, arrow_y + (open ? depth : -depth)},
                              {arrow_x, arrow_y + (open ? -depth : depth)},
                              {arrow_x + half, arrow_y + (open ? depth : -depth)}};
    draw->AddPolyline(points, 3, arrow_colour, ImDrawFlags_None, (std::max)(1.25f, font_size * 0.085f));
    return open;
}

[[nodiscard]] bool menu_combo(const char* label, int* current, const char* const items[], const int count) {
    const char* preview = current && *current >= 0 && *current < count ? items[*current] : "";
    if (!begin_menu_combo(label, preview)) return false;
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        const bool selected = current && *current == i;
        if (ImGui::Selectable(items[i], selected)) {
            if (current) *current = i;
            changed = true;
        }
        if (selected) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return changed;
}

// A panel in the home cards' language: dark fill, thin light border, big rounded corners.
bool panel_begin(const char* id, const ImVec2 size, const float radius = 22.0f) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
    ImGui::PushStyleColor(ImGuiCol_Border, panel_line);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, radius);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
    return ImGui::BeginChild(id, size, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}

void panel_end() {
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

bool menu_button(const char* label, const ImVec2 size = ImVec2(0, 0), const bool primary = false) {
    ImGui::PushStyleColor(ImGuiCol_Button, primary ? colour(247, 248, 250) : colour(42, 44, 50));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, primary ? colour(255, 255, 255) : colour(54, 57, 65));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, primary ? colour(220, 223, 229) : colour(64, 68, 78));
    ImGui::PushStyleColor(ImGuiCol_Text, primary ? colour(19, 21, 25) : white);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Border, colour(255, 255, 255, 34));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return pressed;
}

std::string without_con(std::string name) {
    if (has_extension(name, ".con")) name.resize(name.size() - 4);
    return name;
}

std::string join_path(const std::string_view folder, const std::string_view name) {
    return std::string(folder) + "/" + std::string(name);
}

std::string utf8_path(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::string virtual_text(std::filesystem::path path) {
    std::string text = utf8_path(path.lexically_normal());
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}

// The catalog can hold ten thousand cars, so the type is inferred from the
// folder and file name instead of opening every .eng/.wag at startup.
void classify_vehicle(const std::string_view folder, const std::string_view name, const bool engine, int& category,
                      std::string& kind) {
    if (engine) {
        category = 0;
        kind = "Локомотив";
        return;
    }
    const auto text = lower(std::string(folder) + "/" + std::string(name));
    const auto has = [&text](const std::string_view needle) { return text.find(needle) != std::string::npos; };

    if (has("tender")) {
        category = 4;
        kind = "Тендер";
    } else if (has("pass") || has("pa_") || has("pv_") || has("pl_") || has("salon") || has("mvv") ||
               has("intercity") || has("elektr") || has("suburb") || has("sleep") || has("rest") || has("din") ||
               has("baggage")) {
        category = 1;
        kind = "Пассажирский";
    } else if (has("freight") || has("gond") || has("hopper") || has("flat") || has("tank") || has("cistern") ||
               has("box") || has("ref") || has("cargo") || has("coal") || has("ore") || has("cement") ||
               has("timber") || has("container") || has("auto") || has("carrier") || has("dump") ||
               has("platform") || has("lumber") || has("grain") || has("fr_")) {
        category = 2;
        kind = "Грузовой";
    } else {
        category = 3;
        kind = "Вагон";
    }
}

} // namespace

struct ConsistEditor::Impl {
    struct Vehicle {
        std::string folder;
        std::string name;
        bool engine = false;
        int category = 3; // 0 locomotive, 1 passenger, 2 freight, 3 wagon, 4 other
        std::string kind;
        std::string label;
    };
    struct ConsistFile {
        core::VirtualPath path;
        std::string name;
        std::string folder;
        std::string label;
    };
    struct WagonInfo {
        formats::WagonDefinition wagon;
        std::string error;
        bool loaded = false;
    };
    struct CarVisual {
        std::string title;
        std::string subtitle;
        std::string shape;
        float length = 20.0f;
        bool missing = false;
        std::string error;
    };
    struct ShapeSlot {
        core::VirtualPath path;
        std::future<renderer::StreamedModelAsset> future;
        bool pending = false;
        bool ready = false;
        std::string error;
    };

    struct OrbitRegion {
        ImVec2 min{};
        ImVec2 max{};
    };

    std::shared_ptr<core::Vfs> vfs;
    std::filesystem::path root;
    renderer::ModelRenderer* renderer = nullptr;
    std::unique_ptr<renderer::ModelLibrary> library;
    std::unordered_map<std::string, ShapeSlot> shapes;
    std::vector<CarVisual> cars;
    std::unordered_map<std::string, WagonInfo> wagons;

    std::vector<ConsistFile> consists;
    std::vector<Vehicle> vehicles;
    std::vector<int> consist_filter;
    std::vector<int> vehicle_filter;
    int vehicle_kind = 0; // 0 all, 1 engines, 2 wagons

    formats::ConsistDefinition document;
    std::string file; // virtual path of a saved consist, empty for a new one
    bool dirty = false;
    bool exists = false;
    std::vector<formats::ConsistDefinition> undo;
    std::vector<formats::ConsistDefinition> redo;

    bool active = false;
    bool back_requested = false;
    bool focus_camera = false;
    bool orbit = false;
    OrbitRegion orbit_region;

    char consist_search[128]{};
    char vehicle_search[128]{};
    char save_name[160]{};
    char doc_name[160]{};
    int save_folder = 0; // 0 CONSISTS, 1 CONSISTS_RTS
    int selected_car = -1;
    int selected_vehicle = -1;
    std::string status;
    bool status_error = false;
    bool doc_name_editing = false;
    bool confirm_delete = false;
    bool confirm_discard = false;
    bool back_pending = false;
    std::string pending_path;
    bool open_save_as = false;

    void set_content(std::shared_ptr<core::Vfs> next_vfs, std::filesystem::path next_root) {
        if (vfs == next_vfs && root == next_root) return;
        if (root != next_root) {
            document = {};
            file.clear();
            exists = false;
            dirty = false;
            undo.clear();
            redo.clear();
            selected_car = -1;
        }
        vfs = std::move(next_vfs);
        root = std::move(next_root);
        shapes.clear();
        library.reset();
        wagons.clear();
        consists.clear();
        vehicles.clear();
        if (!root.empty() || vfs) scan();
        if (renderer && vfs) library = std::make_unique<renderer::ModelLibrary>(*renderer, vfs);
        rebuild_cars();
    }

    void scan() {
        consists.clear();
        vehicles.clear();
        if (vfs) {
            const auto add_consists = [&](const std::string_view folder) {
                const auto base = core::VirtualPath::parse(folder);
                if (!base) return;
                std::vector<core::VirtualPath> stack{*base};
                while (!stack.empty()) {
                    const auto here = stack.back();
                    stack.pop_back();
                    for (const auto& entry : vfs->list(here)) {
                        if (entry.directory) {
                            stack.push_back(entry.path);
                        } else if (has_extension(entry.path.filename(), ".con")) {
                            ConsistFile file;
                            file.path = entry.path;
                            file.folder = here.str();
                            file.name = without_con(std::string(entry.path.filename()));
                            file.label = file.name;
                            consists.push_back(std::move(file));
                        }
                    }
                }
            };
            add_consists("TRAINS/CONSISTS_RTS");
            add_consists("TRAINS/CONSISTS");
        }
        if (consists.empty() && !root.empty()) {
            std::error_code error;
            for (const char* name : {"CONSISTS_RTS", "CONSISTS"}) {
                const auto base = root / "TRAINS" / name;
                if (!std::filesystem::is_directory(base, error)) continue;
                for (std::filesystem::recursive_directory_iterator it(base, std::filesystem::directory_options::skip_permission_denied, error), end;
                     it != end; it.increment(error)) {
                    if (error) {
                        error.clear();
                        continue;
                    }
                    if (!it->is_regular_file(error)) {
                        error.clear();
                        continue;
                    }
                    const auto leaf = utf8_path(it->path().filename());
                    if (!has_extension(leaf, ".con")) continue;
                    const auto relative = virtual_text(it->path().lexically_relative(root));
                    const auto path = core::VirtualPath::parse(relative);
                    if (!path) continue;
                    ConsistFile file;
                    file.path = *path;
                    file.folder = virtual_text(it->path().parent_path().lexically_relative(root));
                    file.name = without_con(leaf);
                    file.label = file.name;
                    consists.push_back(std::move(file));
                }
            }
        }
        std::sort(consists.begin(), consists.end(), [](const auto& a, const auto& b) {
            return lower(a.name) < lower(b.name);
        });

        if (vfs) {
            if (const auto base = core::VirtualPath::parse("TRAINS/TRAINSET")) {
                for (const auto& folder : vfs->list(*base)) {
                    if (!folder.directory) continue;
                    for (const auto& file : vfs->list(folder.path)) {
                        if (file.directory) continue;
                        const bool engine = has_extension(file.path.filename(), ".eng");
                        if (!engine && !has_extension(file.path.filename(), ".wag")) continue;
                        Vehicle vehicle;
                        vehicle.folder = std::string(folder.path.filename());
                        vehicle.name = file.path.filename().substr(0, file.path.filename().size() - 4);
                        vehicle.engine = engine;
                        classify_vehicle(vehicle.folder, vehicle.name, engine, vehicle.category, vehicle.kind);
                        vehicle.label = vehicle.name + "  ·  " + vehicle.folder;
                        vehicles.push_back(std::move(vehicle));
                    }
                }
            }
        }
        if (vehicles.empty() && !root.empty()) {
            std::error_code error;
            const auto base = root / "TRAINS" / "TRAINSET";
            if (std::filesystem::is_directory(base, error)) {
                for (std::filesystem::directory_iterator it(base, std::filesystem::directory_options::skip_permission_denied, error), end;
                     it != end; it.increment(error)) {
                    if (error) {
                        error.clear();
                        continue;
                    }
                    if (!it->is_directory(error)) {
                        error.clear();
                        continue;
                    }
                    const std::string folder = utf8_path(it->path().filename());
                    for (std::filesystem::directory_iterator file(it->path(), std::filesystem::directory_options::skip_permission_denied, error), last;
                         file != last; file.increment(error)) {
                        if (error) {
                            error.clear();
                            continue;
                        }
                        if (!file->is_regular_file(error)) {
                            error.clear();
                            continue;
                        }
                        const auto leaf = utf8_path(file->path().filename());
                        const bool engine = has_extension(leaf, ".eng");
                        if (!engine && !has_extension(leaf, ".wag")) continue;
                        Vehicle vehicle;
                        vehicle.folder = folder;
                        vehicle.name = leaf.substr(0, leaf.size() - 4);
                        vehicle.engine = engine;
                        classify_vehicle(vehicle.folder, vehicle.name, engine, vehicle.category, vehicle.kind);
                        vehicle.label = vehicle.name + "  ·  " + vehicle.folder;
                        vehicles.push_back(std::move(vehicle));
                    }
                }
            }
        }
        std::sort(vehicles.begin(), vehicles.end(), [](const auto& a, const auto& b) {
            if (a.category != b.category) return a.category < b.category;
            return lower(a.label) < lower(b.label);
        });
        filter_consists();
        filter_vehicles();
        if (consists.empty()) {
            set_status("Составы не найдены. Проверьте папку установки.", true);
        } else if (vehicles.empty()) {
            set_status("Подвижной состав не найден в TRAINS/TRAINSET.", true);
        }
    }

    void filter_consists() {
        const auto needle = lower(consist_search);
        consist_filter.clear();
        consist_filter.reserve(consists.size());
        for (std::size_t i = 0; i < consists.size(); ++i) {
            if (needle.empty() || lower(consists[i].label).find(needle) != std::string::npos) {
                consist_filter.push_back(static_cast<int>(i));
            }
        }
    }

    void filter_vehicles() {
        const auto needle = lower(vehicle_search);
        vehicle_filter.clear();
        vehicle_filter.reserve(vehicles.size());
        for (std::size_t i = 0; i < vehicles.size(); ++i) {
            const auto& vehicle = vehicles[i];
            if (vehicle_kind > 0 && vehicle.category != vehicle_kind - 1) continue;
            if (needle.empty() || lower(vehicle.label).find(needle) != std::string::npos) {
                vehicle_filter.push_back(static_cast<int>(i));
            }
        }
        selected_vehicle = -1;
    }

    WagonInfo& wagon_for(const formats::ConsistEntry& entry) {
        const auto key = join_path(entry.folder, entry.name) + (entry.engine ? ".eng" : ".wag");
        auto it = wagons.find(key);
        if (it != wagons.end()) return it->second;
        WagonInfo info;
        if (vfs) {
            info.wagon = formats::load_wagon(*vfs, entry.folder, entry.name, entry.engine);
            info.loaded = true;
            info.error = info.wagon.error;
        } else {
            info.error = "Маршрут установки не выбран.";
        }
        return wagons.emplace(key, std::move(info)).first->second;
    }

    void rebuild_cars() {
        cars.clear();
        cars.reserve(document.entries.size());
        for (auto& entry : document.entries) {
            auto& info = wagon_for(entry);
            CarVisual car;
            car.title = info.wagon.display_name.empty() ? entry.name : info.wagon.display_name;
            car.subtitle = entry.folder;
            car.length = info.wagon.length > 0.1f ? info.wagon.length : 20.0f;
            car.error = info.error;
            car.missing = !info.wagon.ok();
            if (info.wagon.ok() && !info.wagon.shape.empty()) {
                std::string shape = info.wagon.shape;
                std::replace(shape.begin(), shape.end(), '\\', '/');
                if (shape.front() == '/') shape.erase(shape.begin());
                car.shape = "TRAINS/TRAINSET/" + entry.folder + "/" + shape;
            }
            cars.push_back(std::move(car));
        }
        if (selected_car >= static_cast<int>(cars.size())) selected_car = static_cast<int>(cars.size()) - 1;
        ensure_shapes();
        focus_camera = true;
    }

    void ensure_shapes() {
        if (!vfs || !library) return;
        for (const auto& car : cars) {
            if (car.shape.empty() || shapes.contains(car.shape)) continue;
            const auto path = core::VirtualPath::parse(car.shape);
            if (!path) continue;
            ShapeSlot slot;
            slot.path = *path;
            const auto vfs_copy = vfs;
            slot.future = std::async(std::launch::async, [vfs_copy, path = *path] {
                return renderer::load_model_asset(*vfs_copy, path, {});
            });
            slot.pending = true;
            shapes.emplace(car.shape, std::move(slot));
        }
    }

    void poll_shapes() {
        for (auto& [key, slot] : shapes) {
            if (!slot.pending || !slot.future.valid()) continue;
            if (slot.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
            auto asset = slot.future.get();
            slot.pending = false;
            if (!asset.ok()) {
                slot.error = asset.error.empty() ? "Не удалось загрузить модель." : asset.error;
                continue;
            }
            if (!library) {
                slot.error = "3-D сцена ещё не готова.";
                continue;
            }
            library->add(std::move(asset));
            slot.ready = true;
        }
    }

    void push_undo() {
        undo.push_back(document);
        if (undo.size() > 100) undo.erase(undo.begin());
        redo.clear();
        dirty = true;
        status.clear();
    }

    void sync_name() {
        std::snprintf(doc_name, sizeof(doc_name), "%s", document.name.c_str());
    }

    // The Save As field starts from the file name the user sees, not from the
    // legacy internal name (which may use a comma and lower case).
    std::string save_hint() const {
        if (file.empty()) return document.name;
        const auto stem = std::filesystem::path(std::filesystem::u8path(file)).stem();
        return utf8_path(stem);
    }

    void reset_document() {
        document = {};
        document.name = "Новый состав";
        document.max_velocity = 33.3333f;
        document.serial = 1;
        document.next_uid = 1;
        file.clear();
        exists = false;
        dirty = false;
        undo.clear();
        redo.clear();
        selected_car = -1;
        sync_name();
        std::snprintf(save_name, sizeof(save_name), "%s", save_hint().c_str());
        rebuild_cars();
    }

    bool load_document(const ConsistFile& chosen) {
        std::optional<std::string> bytes;
        std::string error;
        if (vfs) bytes = vfs->read(chosen.path, &error);
        if (!bytes && !root.empty()) {
            std::ifstream file(root / std::filesystem::u8path(chosen.path.str()), std::ios::binary);
            if (file) {
                std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                if (!data.empty()) bytes = std::move(data);
            } else if (error.empty()) {
                error = "файл не найден";
            }
        }
        if (!bytes) {
            set_status("Не удалось прочитать состав: " + error, true);
            return false;
        }
        auto parsed = formats::parse_consist(*bytes, true);
        if (!parsed.ok()) {
            set_status("Ошибка состава: " + parsed.error, true);
            return false;
        }
        document = std::move(parsed);
        file = chosen.path.str();
        exists = true;
        dirty = false;
        undo.clear();
        redo.clear();
        selected_car = -1;
        sync_name();
        save_folder = file.find("CONSISTS_RTS") != std::string::npos ? 1 : 0;
        std::snprintf(save_name, sizeof(save_name), "%s", save_hint().c_str());
        rebuild_cars();
        set_status("Загружен " + chosen.label);
        return true;
    }

    void add_vehicle(const int index) {
        if (index < 0 || index >= static_cast<int>(vehicles.size())) return;
        const auto& vehicle = vehicles[index];
        push_undo();
        formats::ConsistEntry entry;
        entry.engine = vehicle.engine;
        entry.name = vehicle.name;
        entry.folder = vehicle.folder;
        std::uint32_t uid = document.next_uid.value_or(1);
        if (!document.next_uid) {
            for (const auto& existing : document.entries) uid = (std::max)(uid, existing.uid + 1);
        }
        entry.uid = uid;
        document.next_uid = uid + 1;
        document.entries.push_back(std::move(entry));
        selected_car = static_cast<int>(document.entries.size()) - 1;
        rebuild_cars();
    }

    void remove_car(const int index) {
        if (index < 0 || index >= static_cast<int>(document.entries.size())) return;
        push_undo();
        document.entries.erase(document.entries.begin() + index);
        selected_car = std::min(index, static_cast<int>(document.entries.size()) - 1);
        rebuild_cars();
    }

    void move_car(const int index, const int by) {
        const int to = index + by;
        if (index < 0 || index >= static_cast<int>(document.entries.size()) || to < 0 ||
            to >= static_cast<int>(document.entries.size())) return;
        push_undo();
        std::swap(document.entries[index], document.entries[to]);
        selected_car = to;
        rebuild_cars();
    }

    void flip_car(const int index) {
        if (index < 0 || index >= static_cast<int>(document.entries.size())) return;
        push_undo();
        document.entries[index].flipped = !document.entries[index].flipped;
        rebuild_cars();
    }

    void undo_one() {
        if (undo.empty()) return;
        redo.push_back(document);
        document = std::move(undo.back());
        undo.pop_back();
        dirty = true;
        status.clear();
        sync_name();
        rebuild_cars();
    }

    void redo_one() {
        if (redo.empty()) return;
        undo.push_back(document);
        document = std::move(redo.back());
        redo.pop_back();
        dirty = true;
        status.clear();
        sync_name();
        rebuild_cars();
    }

    void set_status(std::string text, const bool error = false) {
        status = std::move(text);
        status_error = error;
    }

    std::filesystem::path save_path(const std::string_view name, const int folder) const {
        std::string stem(name);
        if (!has_extension(stem, ".con")) stem += ".con";
        return root / "TRAINS" / (folder == 1 ? "CONSISTS_RTS" : "CONSISTS") / std::filesystem::u8path(stem);
    }

    bool save(bool as) {
        if (!as && file.empty()) {
            open_save_as = true;
            return false;
        }
        std::string name = document.name;
        int folder = 0;
        if (as || file.empty()) {
            name = save_name;
            folder = save_folder;
        } else {
            const auto slash = file.find_last_of('/');
            if (slash != std::string::npos) {
                const auto folder_name = file.substr(0, slash);
                folder = folder_name.find("CONSISTS_RTS") != std::string::npos ? 1 : 0;
                name = file.substr(slash + 1);
            }
        }
        if (name.empty()) {
            set_status("Введите имя состава.", true);
            return false;
        }
        if (name.find_first_of("\\/:*?\"<>|") != std::string::npos) {
            set_status("Имя содержит недопустимые символы.", true);
            return false;
        }
        const bool new_file = as || file.empty();
        const auto path = new_file ? save_path(name, folder) : root / std::filesystem::u8path(file);
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (new_file) document.name = without_con(std::string(name));
        std::string error;
        if (!formats::save_consist(path, document, error)) {
            set_status("Не удалось сохранить: " + error, true);
            return false;
        }
        if (new_file) {
            file = "TRAINS/" + std::string(folder == 1 ? "CONSISTS_RTS/" : "CONSISTS/") + without_con(std::string(name)) + ".con";
        }
        exists = true;
        dirty = false;
        sync_name();
        set_status("Сохранено: " + path.filename().string());
        scan();
        return true;
    }

    void duplicate() {
        push_undo();
        auto copy = document;
        copy.name += " копия";
        document = std::move(copy);
        file.clear();
        exists = false;
        dirty = true;
        save_name[0] = '\0';
        std::snprintf(save_name, sizeof(save_name), "%s", save_hint().c_str());
        sync_name();
        rebuild_cars();
    }

    void delete_file() {
        if (file.empty()) return;
        std::error_code ec;
        const auto path = root / std::filesystem::u8path(file);
        std::filesystem::remove(path, ec);
        if (ec) {
            set_status("Не удалось удалить: " + ec.message(), true);
            return;
        }
        std::error_code ignored;
        auto backup = path;
        backup += ".bak";
        std::filesystem::remove(backup, ignored);
        set_status("Состав удалён.");
        file.clear();
        exists = false;
        dirty = false;
        reset_document();
        dirty = false;
        scan();
    }

    void select_consist(const int filtered_index) {
        if (filtered_index < 0 || filtered_index >= static_cast<int>(consist_filter.size())) return;
        const auto& chosen = consists[consist_filter[filtered_index]];
        if (dirty) {
            pending_path = chosen.path.str();
            confirm_discard = true;
            return;
        }
        load_document(chosen);
    }

    void request_back() {
        if (dirty) {
            back_pending = true;
            confirm_discard = true;
        } else {
            active = false;
            back_requested = true;
        }
    }

    void update(viewer::ViewerCamera& camera, const viewer::SceneInput&) {
        if (!active) return;
        poll_shapes();
        if (library) library->update();
        const ImVec2 display = ImGui::GetCurrentContext() ? ImGui::GetIO().DisplaySize : ImVec2{1280.0f, 720.0f};
        const PreviewRect preview = preview_rect(display);
        if (focus_camera) {
            focus_camera = false;
            float total = 0.0f;
            for (const auto& car : cars) total += car.length + 0.15f;
            camera.yaw = 0.9f;
            camera.pitch = 0.22f;
            camera.target = consist_centre;
            camera.distance = fit_camera(camera, display, preview, total);
        }
        if (!camera.fly) aim_camera(camera, display, preview);
        if (!ImGui::GetCurrentContext()) return;
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
        const bool inside = io.MousePos.x >= orbit_region.min.x && io.MousePos.x <= orbit_region.max.x &&
                            io.MousePos.y >= orbit_region.min.y && io.MousePos.y <= orbit_region.max.y;
        if (!inside) return;
        if (io.MouseWheel != 0.0f) camera.zoom(io.MouseWheel);
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) camera.rotate(io.MouseDelta.x, io.MouseDelta.y);
    }

    // Keep the train centred in the free rectangle between the panels, not in
    // the middle of the whole window (where the panels cut it off).
    void aim_camera(viewer::ViewerCamera& camera, const ImVec2 display, const PreviewRect& preview) const {
        const float tan_half = std::tan(camera_fov(camera) * 0.5f);
        const float aspect = camera.aspect > 0.01f ? camera.aspect : display.x / display.y;
        const float dx = (preview.left + preview.right - display.x) / display.x;
        const float dy = (display.y - preview.top - preview.bottom) / display.y;
        const float cp = std::cos(camera.pitch);
        const float sp = std::sin(camera.pitch);
        const glm::vec3 forward{-cp * std::sin(camera.yaw), -sp, -cp * std::cos(camera.yaw)};
        const glm::vec3 right = glm::normalize(glm::cross(forward, {0.0f, 1.0f, 0.0f}));
        const glm::vec3 up = glm::cross(right, forward);
        const float side = -dx * camera.distance * tan_half * aspect;
        const float rise = dy * camera.distance * tan_half;
        camera.target = consist_centre - right * side - up * rise;
    }

    // Distance that fits the consist's box into the visible centre rectangle.
    [[nodiscard]] float fit_camera(const viewer::ViewerCamera& camera, const ImVec2 display, const PreviewRect& preview,
                                   const float total) const {
        if (total <= 0.01f) return 18.0f;
        const float tan_half = std::tan(camera_fov(camera) * 0.5f);
        const float aspect = camera.aspect > 0.01f ? camera.aspect : display.x / display.y;
        const float avail_x = (std::max)(preview.right - preview.left, 80.0f) / display.x * 0.92f;
        const float avail_y = (std::max)(preview.bottom - preview.top, 80.0f) / display.y * 0.92f;
        const float cp = std::cos(camera.pitch);
        const float sp = std::sin(camera.pitch);
        const glm::vec3 forward{-cp * std::sin(camera.yaw), -sp, -cp * std::cos(camera.yaw)};
        const glm::vec3 right = glm::normalize(glm::cross(forward, {0.0f, 1.0f, 0.0f}));
        const glm::vec3 up = glm::cross(right, forward);
        const float hx = total * 0.5f;
        const float hy = 2.5f;
        const float hz = 1.8f;
        float distance = 6.0f;
        for (const float sx : {-1.0f, 1.0f}) {
            for (const float sy : {-1.0f, 1.0f}) {
                for (const float sz : {-1.0f, 1.0f}) {
                    const glm::vec3 corner{sx * hx, sy * hy, sz * hz};
                    const float depth = glm::dot(corner, forward);
                    distance = (std::max)(distance, std::abs(glm::dot(corner, right)) / (avail_x * tan_half * aspect) - depth);
                    distance = (std::max)(distance, std::abs(glm::dot(corner, up)) / (avail_y * tan_half) - depth);
                }
            }
        }
        return std::clamp(distance, 6.0f, 500.0f);
    }

    void set_orbit_region(const ImVec2 display) {
        const PreviewRect preview = preview_rect(display);
        orbit_region.min = {preview.left, preview.top};
        orbit_region.max = {preview.right, preview.bottom};
        if (orbit_region.max.x < orbit_region.min.x + 80.0f) orbit_region.max.x = orbit_region.min.x + 80.0f;
        if (orbit_region.max.y < orbit_region.min.y + 80.0f) orbit_region.max.y = orbit_region.min.y + 80.0f;
    }

    void submit(renderer::ModelRenderer& renderer, const viewer::FrameView&) {
        if (!library) return;
        float total = 0.0f;
        for (const auto& car : cars) total += car.length + 0.15f;
        // Consist entries run from the train's front to its rear.  The preview
        // looks along +X, so the first car sits at +X and later cars extend
        // towards -X; laying them the other way made mirrored section shapes
        // (2ES6, VL80) face each other instead of outwards.
        float at = total * 0.5f;
        for (std::size_t i = 0; i < cars.size(); ++i) {
            const auto& car = cars[i];
            const float centre = at - car.length * 0.5f;
            at -= car.length + 0.15f;
            if (car.shape.empty()) continue;
            const auto path = core::VirtualPath::parse(car.shape);
            if (!path) continue;
            auto* model = library->find(*path);
            if (!model) continue;
            glm::mat4 transform = glm::translate(glm::mat4{1.0f}, {centre, 0.0f, 0.0f});
            transform = glm::rotate(transform, glm::radians(90.0f), {0.0f, 1.0f, 0.0f});
            if (i < document.entries.size() && document.entries[i].flipped) {
                transform = glm::rotate(transform, glm::radians(180.0f), {0.0f, 1.0f, 0.0f});
            }
            renderer.submit(*model, transform);
        }
    }

    void draw();
    void draw_header(const ImVec2 display);
    void draw_consist_list(const ImVec2 min, const ImVec2 size);
    void draw_vehicle_list(const ImVec2 min, const ImVec2 size);
    void draw_car_strip(const ImVec2 min, const ImVec2 size);
    void draw_properties(const ImVec2 min, const ImVec2 size);
    void draw_modals();
};

void ConsistEditor::Impl::draw_header(const ImVec2 display) {
    auto* draw = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos({24.0f, 22.0f});
    if (menu_button("<", {36.0f, 36.0f})) request_back();

    const float right = display.x - 24.0f;
    text_at(draw, ui::heading_font(), 29.0f, {74.0f, 23.0f}, white, "Редактор составов");

    struct Action {
        const char* label;
        bool primary;
    };
    constexpr Action actions[] = {
        {"Удалить", false},
        {"Дублировать", false},
        {"Новый", false},
        {"Сохранить как", false},
        {"Сохранить", true},
    };
    constexpr float gap = 8.0f;
    float width[5]{};
    float total = gap * 4.0f;
    for (std::size_t i = 0; i < 5; ++i) {
        width[i] = (std::max)(76.0f, ImGui::CalcTextSize(actions[i].label).x + 26.0f);
        total += width[i];
    }
    float x = right - total;
    for (std::size_t i = 0; i < 5; ++i) {
        ImGui::SetCursorScreenPos({x, 24.0f});
        if (menu_button(actions[i].label, {width[i], 32.0f}, actions[i].primary)) {
            switch (i) {
            case 0:
                confirm_delete = true;
                break;
            case 1:
                duplicate();
                break;
            case 2:
                if (dirty) confirm_discard = true;
                else reset_document();
                break;
            case 3:
                std::snprintf(save_name, sizeof(save_name), "%s", save_hint().c_str());
                open_save_as = true;
                break;
            case 4:
                save(false);
                break;
            default:
                break;
            }
        }
        x += width[i] + gap;
    }
}

void ConsistEditor::Impl::draw_consist_list(const ImVec2 min, const ImVec2 size) {
    ImGui::SetCursorScreenPos(min);
    if (!panel_begin("##consists", size)) {
        panel_end();
        return;
    }
    text_at(ImGui::GetWindowDrawList(), ui::button_font(), 17.0f, ImGui::GetCursorScreenPos(), white,
            "Составы · " + std::to_string(consists.size()));
    ImGui::Dummy({0.0f, 24.0f});
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##consist_search", "Поиск состава", consist_search, sizeof(consist_search))) {
        filter_consists();
    }
    ImGui::Dummy({0.0f, 6.0f});
    const float list_height = std::max(80.0f, ImGui::GetContentRegionAvail().y - 88.0f);
    ImGui::BeginChild("##consist_scroll", {0.0f, list_height}, ImGuiChildFlags_None);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(consist_filter.size()), 25.0f);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const auto& item = consists[consist_filter[row]];
            ImGui::PushID(row);
            const bool selected = file == item.path.str();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float row_width = ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable(("##con" + std::to_string(row)).c_str(), selected, 0, {row_width, 23.0f})) {
                select_consist(row);
            }
            text_at(ImGui::GetWindowDrawList(), ui::body_font(), 14.5f, {at.x + 8.0f, at.y + 3.0f},
                    selected ? white : grey, item.label);
            ImGui::PopID();
        }
    }
    if (consist_filter.empty()) {
        ImGui::Dummy({0.0f, 6.0f});
        text_at(ImGui::GetWindowDrawList(), ui::small_font(), 12.0f, ImGui::GetCursorScreenPos(), dim,
                "Составы не найдены");
    }
    ImGui::EndChild();
    ImGui::Dummy({0.0f, 6.0f});
    const float half = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;
    if (menu_button("Отменить", {half, 28.0f})) undo_one();
    ImGui::SameLine();
    if (menu_button("Повторить", {half, 28.0f})) redo_one();
    if (menu_button("＋ Новый состав", {-1.0f, 28.0f})) {
        if (dirty) confirm_discard = true;
        else reset_document();
    }
    panel_end();
}

void ConsistEditor::Impl::draw_vehicle_list(const ImVec2 min, const ImVec2 size) {
    ImGui::SetCursorScreenPos(min);
    if (!panel_begin("##vehicles", size)) {
        panel_end();
        return;
    }
    text_at(ImGui::GetWindowDrawList(), ui::button_font(), 15.0f, ImGui::GetCursorScreenPos(), white, "Подвижной состав");
    text_at(ImGui::GetWindowDrawList(), ui::small_font(), 11.0f, ImGui::GetCursorScreenPos() + ImVec2{0.0f, 21.0f}, dim,
            "TRAINS/TRAINSET · " + std::to_string(vehicles.size()) + " единиц");
    ImGui::Dummy({0.0f, 38.0f});
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##vehicle_search", "Поиск по названию или папке", vehicle_search, sizeof(vehicle_search))) {
        filter_vehicles();
    }
    ImGui::Dummy({0.0f, 4.0f});
    ImGui::SetNextItemWidth(-1.0f);
    const char* kinds[] = {"Все", "Локомотивы", "Пассажирские", "Грузовые", "Вагоны", "Прочие"};
    if (menu_combo("##kind", &vehicle_kind, kinds, 6)) filter_vehicles();
    ImGui::Dummy({0.0f, 6.0f});
    const float list_height = std::max(80.0f, ImGui::GetContentRegionAvail().y - 44.0f);
    ImGui::BeginChild("##vehicle_scroll", {0.0f, list_height}, ImGuiChildFlags_None);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(vehicle_filter.size()), 23.0f);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const int index = vehicle_filter[row];
            const auto& vehicle = vehicles[index];
            ImGui::PushID(index);
            const bool selected = selected_vehicle == index;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float row_width = ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable(("##veh" + std::to_string(index)).c_str(), selected, 0, {row_width, 22.0f})) {
                selected_vehicle = index;
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) add_vehicle(index);
            text_at(ImGui::GetWindowDrawList(), ui::body_font(), 14.0f, {at.x + 8.0f, at.y + 3.0f},
                    vehicle.engine ? accent : (selected ? white : grey), vehicle.label);
            ImGui::PopID();
        }
    }
    if (vehicle_filter.empty()) {
        ImGui::Dummy({0.0f, 6.0f});
        text_at(ImGui::GetWindowDrawList(), ui::small_font(), 12.0f, ImGui::GetCursorScreenPos(), dim,
                "Подвижной состав не найден");
    }
    ImGui::EndChild();
    ImGui::Dummy({0.0f, 6.0f});
    if (menu_button("＋ Добавить в состав", {-1.0f, 30.0f}, selected_vehicle >= 0) && selected_vehicle >= 0) {
        add_vehicle(selected_vehicle);
    }
    panel_end();
}

void ConsistEditor::Impl::draw_car_strip(const ImVec2 min, const ImVec2 size) {
    ImGui::SetCursorScreenPos(min);
    if (!panel_begin("##cars", size)) {
        panel_end();
        return;
    }
    text_at(ImGui::GetWindowDrawList(), ui::button_font(), 16.0f, ImGui::GetCursorScreenPos(), white, "Порядок вагонов");
    ImGui::Dummy({0.0f, 20.0f});
    text_at(ImGui::GetWindowDrawList(), ui::small_font(), 11.5f, ImGui::GetCursorScreenPos(), dim,
            "двойной щелчок — развернуть · стрелки — порядок");
    ImGui::Dummy({0.0f, 16.0f});
    ImGui::BeginChild("##car_scroll", {0.0f, 0.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    for (int i = 0; i < static_cast<int>(cars.size()); ++i) {
        ImGui::PushID(i);
        const auto& car = cars[i];
        const ImVec2 card_size{156.0f, 78.0f};
        ImGui::BeginGroup();
        if (ImGui::InvisibleButton("##car", card_size)) selected_car = i;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) flip_car(i);
        const bool selected = selected_car == i;
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetItemRectMin();
        draw->AddRectFilled(p, p + card_size, selected ? colour(38, 40, 47) : colour(25, 26, 30), 12.0f);
        draw->AddRect(p, p + card_size, selected ? accent : panel_line, 12.0f, 0, 1.0f);
        const std::string number = std::to_string(i + 1);
        text_at(draw, ui::small_font(), 12.0f, p + ImVec2{10.0f, 12.0f}, dim, number);
        const float number_width = text_size(ui::small_font(), 12.0f, number).x;
        text_at(draw, ui::body_font(), 14.0f, p + ImVec2{10.0f + number_width + 8.0f, 11.0f}, car.missing ? danger : white,
                car.title);
        text_at(draw, ui::small_font(), 11.5f, p + ImVec2{10.0f, 34.0f}, grey, car.subtitle);
        const std::string subtype = document.entries[i].engine ? (document.entries[i].cold ? "холодный" : "локомотив") : "вагон";
        text_at(draw, ui::small_font(), 11.5f, p + ImVec2{10.0f, 53.0f}, document.entries[i].flipped ? accent : dim,
                subtype + (document.entries[i].flipped ? " · развёрнут" : ""));
        ImGui::EndGroup();
        ImGui::SameLine();
        ImGui::PopID();
    }
    ImGui::EndChild();
    panel_end();
}

void ConsistEditor::Impl::draw_properties(const ImVec2 min, const ImVec2 size) {
    ImGui::SetCursorScreenPos(min);
    if (!panel_begin("##properties", size)) {
        panel_end();
        return;
    }
    auto* draw = ImGui::GetWindowDrawList();
    const float row_width = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Состав");
    ImGui::SameLine(74.0f);
    const bool show_uid = row_width > 300.0f;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float uid_width = show_uid ? 68.0f : 0.0f;
    ImGui::SetNextItemWidth(std::clamp(row_width - 74.0f - (show_uid ? uid_width + gap : 0.0f), 120.0f, 420.0f));
    char name_buffer[160];
    std::snprintf(name_buffer, sizeof(name_buffer), "%s", doc_name);
    if (ImGui::InputText("##doc_name", name_buffer, sizeof(name_buffer))) {
        if (!doc_name_editing) {
            push_undo();
            doc_name_editing = true;
        }
        std::snprintf(doc_name, sizeof(doc_name), "%s", name_buffer);
        document.name = doc_name;
        dirty = true;
    }
    if (ImGui::IsItemDeactivated()) doc_name_editing = false;
    if (show_uid) {
        ImGui::SameLine();
        text_at(draw, ui::small_font(), 11.0f, {ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 6.0f}, dim,
                "UID " + std::to_string(document.next_uid.value_or(1)));
    }
    ImGui::Dummy({0.0f, 4.0f});

    if (selected_car < 0 || selected_car >= static_cast<int>(document.entries.size())) {
        text_at(draw, ui::body_font(), 14.5f, ImGui::GetCursorScreenPos(), grey,
                "Выберите вагон в составе, чтобы изменить его свойства.");
        panel_end();
        return;
    }
    auto& entry = document.entries[selected_car];
    auto& car = cars[selected_car];
    if (!car.shape.empty()) {
        const auto slot = shapes.find(car.shape);
        if (slot != shapes.end() && !slot->second.error.empty()) car.error = slot->second.error;
    }
    text_at(draw, ui::body_font(), 15.0f, ImGui::GetCursorScreenPos(), white,
            "№ " + std::to_string(selected_car + 1) + " · " + car.title);
    ImGui::Dummy({0.0f, 22.0f});
    if (menu_button("←", {34.0f, 26.0f})) move_car(selected_car, -1);
    ImGui::SameLine();
    if (menu_button("→", {34.0f, 26.0f})) move_car(selected_car, 1);
    ImGui::SameLine();
    if (menu_button(entry.flipped ? "Вернуть" : "Развернуть", {100.0f, 26.0f})) flip_car(selected_car);
    ImGui::SameLine();
    if (menu_button("Удалить", {82.0f, 26.0f})) remove_car(selected_car);
    if (!car.error.empty()) {
        text_at(draw, ui::small_font(), 12.0f, ImGui::GetCursorScreenPos(), danger, car.error);
    } else {
        text_at(draw, ui::small_font(), 12.0f, ImGui::GetCursorScreenPos(), dim,
                entry.name + " · " + entry.folder + " · " + std::to_string(static_cast<int>(car.length * 100.0f) / 100.0f) + " м");
    }
    panel_end();
}

void ConsistEditor::Impl::draw_modals() {
    if (open_save_as) {
        ImGui::OpenPopup("Сохранить как##saveas");
        open_save_as = false;
    }
    if (ImGui::BeginPopupModal("Сохранить как##saveas", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Имя состава");
        ImGui::SetNextItemWidth(420.0f);
        ImGui::InputText("##save_name", save_name, sizeof(save_name));
        ImGui::TextUnformatted("Папка");
        ImGui::RadioButton("TRAINS/CONSISTS", &save_folder, 0);
        ImGui::SameLine();
        ImGui::RadioButton("TRAINS/CONSISTS_RTS", &save_folder, 1);
        ImGui::Dummy({0.0f, 8.0f});
        if (menu_button("Сохранить", {140.0f, 32.0f}, true)) {
            if (save(true)) ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (menu_button("Отмена", {100.0f, 32.0f})) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (confirm_delete) {
        ImGui::OpenPopup("Удалить состав?##delete");
        confirm_delete = false;
    }
    constexpr ImVec2 dialogue_size{780.0f, 300.0f};
    bool delete_closed = false;
    if (dialogs::begin_dialogue("Удалить состав?##delete", "Удаление состава", dialogue_size, delete_closed)) {
        (void)delete_closed;
        dialogs::dialogue_text_wrap(dialogue_size);
        ImGui::TextUnformatted("Удалить файл состава с диска?");
        ImGui::TextDisabled("Резервная копия .con.bak останется рядом.");
        ImGui::PopTextWrapPos();
        constexpr float cancel_width = 180.0f;
        constexpr float action_width = 190.0f;
        constexpr float gap = 16.0f;
        dialogs::dialogue_actions(dialogue_size, cancel_width + gap + action_width);
        if (menu_button("Отмена", {cancel_width, 44.0f})) ImGui::CloseCurrentPopup();
        ImGui::SameLine(0.0f, gap);
        if (menu_button("Удалить", {action_width, 44.0f}, true)) {
            delete_file();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (confirm_discard) {
        ImGui::OpenPopup("Несохранённые изменения##discard");
        confirm_discard = false;
    }
    bool discard_closed = false;
    if (dialogs::begin_dialogue("Несохранённые изменения##discard", "Несохранённые изменения", dialogue_size, discard_closed)) {
        if (discard_closed) {
            pending_path.clear();
            back_pending = false;
        }
        dialogs::dialogue_text_wrap(dialogue_size);
        ImGui::TextUnformatted("Если продолжить, несохранённые правки состава будут потеряны.");
        dialogs::dialogue_align();
        ImGui::TextDisabled("Сохранить изменения можно кнопкой «Сохранить» в шапке редактора.");
        ImGui::PopTextWrapPos();
        constexpr float cancel_width = 180.0f;
        constexpr float continue_width = 190.0f;
        constexpr float gap = 16.0f;
        dialogs::dialogue_actions(dialogue_size, cancel_width + gap + continue_width);
        if (menu_button("Отмена", {cancel_width, 44.0f})) {
            pending_path.clear();
            back_pending = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, gap);
        if (menu_button("Продолжить", {continue_width, 44.0f}, true)) {
            if (!pending_path.empty()) {
                const auto path = pending_path;
                pending_path.clear();
                back_pending = false;
                dirty = false;
                for (const auto& item : consists) {
                    if (item.path.str() != path) continue;
                    load_document(item);
                    break;
                }
            } else if (back_pending) {
                back_pending = false;
                dirty = false;
                active = false;
                back_requested = true;
            } else {
                dirty = false;
                reset_document();
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void ConsistEditor::Impl::draw() {
    active = true;
    ImGui::PushFont(ui::body_font());
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 22.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 22.0f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, colour(255, 255, 255, 13));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, colour(255, 255, 255, 23));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, colour(255, 255, 255, 33));
    ImGui::PushStyleColor(ImGuiCol_Header, colour(255, 255, 255, 26));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, colour(255, 255, 255, 36));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, colour(255, 255, 255, 46));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, colour(23, 24, 28, 252));
    ImGui::PushStyleColor(ImGuiCol_TitleBg, colour(23, 24, 28));
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, colour(30, 32, 37));
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, colour(5, 6, 9, 199));
    ImGui::PushStyleColor(ImGuiCol_Border, colour(255, 255, 255, 31));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float panel_top = editor_panel_top;
    const float left_width = editor_left_width;
    const float right_width = editor_right_width;
    const float bottom_height = editor_bottom_height;
    const float centre = editor_centre_x;
    const float right_x = display.x - right_width - editor_edge;
    set_orbit_region(display);

    auto* draw = ImGui::GetWindowDrawList();
    draw_header(display);

    draw_consist_list({editor_edge, panel_top}, {left_width, display.y - panel_top - editor_edge});
    draw_vehicle_list({right_x, panel_top}, {right_width, display.y - panel_top - editor_edge});
    const float centre_width = right_x - centre - editor_centre_gap;
    const float properties_height = editor_properties_height;
    const float strip_top = display.y - bottom_height - editor_edge;
    draw_properties({centre, panel_top}, {centre_width, properties_height});
    draw_car_strip({centre, strip_top}, {centre_width, bottom_height});

    if (cars.empty()) {
        const PreviewRect preview = preview_rect(display);
        const auto size = text_size(ui::heading_font(), 22.0f, "Добавьте подвижной состав");
        text_at(draw, ui::heading_font(), 22.0f,
                {(preview.left + preview.right - size.x) * 0.5f, (preview.top + preview.bottom - size.y) * 0.5f}, grey,
                "Добавьте подвижной состав");
    }
    if (!cars.empty()) {
        int loading = 0;
        int failed = 0;
        std::string first_error;
        for (const auto& car : cars) {
            if (car.shape.empty()) {
                ++failed;
                if (first_error.empty()) first_error = car.error.empty() ? "у вагона не указана модель" : car.error;
                continue;
            }
            const auto it = shapes.find(car.shape);
            if (it == shapes.end() || it->second.pending) {
                ++loading;
            } else if (!it->second.error.empty()) {
                ++failed;
                if (first_error.empty()) first_error = it->second.error;
            }
        }
        if (loading > 0) {
            text_at(draw, ui::small_font(), 12.0f, {centre, strip_top - 76.0f}, dim,
                    "3D: загрузка моделей — " + std::to_string(loading));
        } else if (failed > 0) {
            text_at(draw, ui::small_font(), 12.0f, {centre, strip_top - 76.0f}, danger,
                    "3D: " + std::to_string(failed) + " без модели — " + first_error);
        }
    }
    // Success is visible in the document itself; only a real error needs a
    // message. This also keeps the blue save/load toast off the canvas.
    if (!status.empty() && status_error) {
        text_at(draw, ui::small_font(), 13.0f, {centre, strip_top - 76.0f}, danger, status);
    }

    ImGuiIO& io = ImGui::GetIO();
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    if (!popup && !io.WantTextInput) {
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) undo_one();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) redo_one();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) save(false);
        if (selected_car >= 0 && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) remove_car(selected_car);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) request_back();
    }

    draw_modals();
    ImGui::PopStyleColor(11);
    ImGui::PopStyleVar(5);
    ImGui::PopFont();
}

ConsistEditor::ConsistEditor() : impl_(std::make_unique<Impl>()) {}
ConsistEditor::~ConsistEditor() = default;

void ConsistEditor::set_content(std::shared_ptr<core::Vfs> vfs, std::filesystem::path root) {
    impl_->set_content(std::move(vfs), std::move(root));
}

void ConsistEditor::open() {
    impl_->active = true;
    impl_->back_requested = false;
    if (impl_->consists.empty()) impl_->scan();
    if (impl_->document.entries.empty() && !impl_->exists) {
        impl_->reset_document();
        impl_->dirty = false;
        impl_->sync_name();
    }
    impl_->focus_camera = true;
}

bool ConsistEditor::take_back_request() {
    if (!impl_->back_requested) return false;
    impl_->back_requested = false;
    impl_->active = false;
    return true;
}

void ConsistEditor::attach(const viewer::SceneGpu& gpu) {
    impl_->renderer = &gpu.models;
    if (!impl_->library && impl_->vfs) impl_->library = std::make_unique<renderer::ModelLibrary>(gpu.models, impl_->vfs);
    impl_->rebuild_cars();
}

void ConsistEditor::detach() {
    impl_->library.reset();
    impl_->renderer = nullptr;
    impl_->shapes.clear();
}

void ConsistEditor::update(renderer::ModelRenderer&, viewer::ViewerCamera& camera, const viewer::SceneInput& input) {
    impl_->update(camera, input);
}

void ConsistEditor::submit(renderer::ModelRenderer& renderer, const viewer::FrameView& frame) {
    if (impl_->active) impl_->submit(renderer, frame);
}

bool ConsistEditor::wants_3d() const {
    return impl_->active && impl_->library && !impl_->cars.empty();
}

void ConsistEditor::draw() {
    impl_->draw();
}

bool ConsistEditor::active() const {
    return impl_->active;
}

} // namespace openrts::game

