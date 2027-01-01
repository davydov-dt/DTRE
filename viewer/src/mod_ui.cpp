// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "mod_ui.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <array>
#include <map>
#include <set>

#include <glm/glm.hpp>
#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/sound_bank.hpp>
#include <openrts/core/virtual_path.hpp>

#include "train_displays.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

#if defined(OPENRTS_HAS_RMLUI) && defined(OPENRTS_HAS_IMGUI) && defined(OPENRTS_HAS_GLFW) && defined(OPENRTS_HAS_WGPU)
#define OPENRTS_MOD_UI 1
#include <GLFW/glfw3.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <imgui.h>
#include <openrts/assets/model.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>

#include "game_keys.hpp"
#include "gamepad.hpp"
#include "rml_render.hpp"
#endif

namespace openrts::viewer {

const std::string& mods_theme_rcss() {
    // openRTS's dark look; RmlUi has no style of its own for HTML's
    // elements, so their display is set here too.
    static const std::string text = R"(/* The script mods' documents' look (docs/mods-api.md, "ui"). */
body, div, p, h1, h2, h3, h4, form, ul, ol, li, pre, hr, header, footer, section, label.block { display: block; }
table { display: table; }
tr { display: table-row; }
td, th { display: table-cell; }
col { display: table-column; }
colgroup { display: table-column-group; }
thead, tbody, tfoot { display: table-row-group; }
em, i { font-style: italic; }
strong, b, th { font-weight: bold; }
body {
    font-family: Arial;
    font-size: 15px;
    color: #e6e8eb;
    background-color: #1d2026f2;
    padding: 10px 12px;
    width: 480px;
}
h1 { font-size: 20px; font-weight: bold; margin: 0 0 8px 0; color: #ffffff; }
h2 { font-size: 17px; font-weight: bold; margin: 8px 0 6px 0; }
h3 { font-size: 15px; font-weight: bold; margin: 6px 0 4px 0; }
p { margin: 0 0 6px 0; }
hr { height: 1px; background-color: #3c424c; margin: 6px 0; }
td, th { padding: 2px 6px; vertical-align: top; }
th { color: #ffffff; border-bottom: 1px #4a515c; }
tr:nth-child(even) td { background-color: #ffffff0a; }
button {
    display: inline-block;
    padding: 5px 12px;
    margin: 6px 6px 0 0;
    background-color: #2d5a87;
    border: 1px #4a7fb5;
    border-radius: 3px;
    color: #ffffff;
    text-align: center;
}
button:hover { background-color: #3a73ab; }
button:active { background-color: #23486d; }
button:disabled { background-color: #3a3f47; color: #8a9099; border-color: #4a515c; }
input, select, textarea {
    display: inline-block;
    background-color: #2a2e35;
    border: 1px #4a515c;
    color: #ffffff;
    padding: 3px 5px;
    margin: 2px 0;
}
input:focus, select:focus, textarea:focus { border-color: #5b95d0; }
input[type="text"], input[type="password"], input[type="number"] { width: 220px; }
input[type="checkbox"], input[type="radio"] { width: 14px; height: 14px; padding: 0; margin: 2px 6px 2px 0; }
input[type="checkbox"]:checked, input[type="radio"]:checked { background-color: #3a73ab; }
input[type="range"] { width: 220px; height: 14px; }
input[type="range"] slidertrack { height: 4px; margin-top: 5px; background-color: #4a515c; }
input[type="range"] sliderbar { width: 10px; height: 14px; background-color: #5b95d0; }
textarea { width: 320px; height: 80px; }
select { width: 220px; }
select selectbox { background-color: #2a2e35; border: 1px #4a515c; margin-top: 1px; }
select selectbox option { padding: 3px 5px; }
select selectbox option:hover { background-color: #3a73ab; }
scrollbarvertical { width: 10px; margin-left: 2px; }
scrollbarvertical slidertrack { background-color: #2a2e35; }
scrollbarvertical sliderbar { background-color: #5a6270; min-height: 20px; border-radius: 4px; }
scrollbarvertical sliderbar:hover { background-color: #707a89; }
scrollbarhorizontal { height: 10px; margin-top: 2px; }
scrollbarhorizontal slidertrack { background-color: #2a2e35; }
scrollbarhorizontal sliderbar { background-color: #5a6270; min-width: 20px; border-radius: 4px; }
scrollbarhorizontal sliderbar:hover { background-color: #707a89; }
scrollbarcorner { background-color: #2a2e35; }
.hint { color: #a9b0ba; font-size: 13px; }
.warning { color: #f0c060; }
.error { color: #f07a6a; }
)";
    return text;
}

#ifdef OPENRTS_MOD_UI

namespace {

// A HUD's and a screen's own defaults, linked right after the theme (a
// document's own `body { }` after them wins).
const std::string hud_rcss = "body { background-color: #1d2026b0; width: 320px; padding: 6px 8px; }\n";
const std::string screen_rcss = "body { background-color: #000000; padding: 0; }\n";

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// A point of the world in the scene's coordinates.
[[nodiscard]] glm::vec3 scene_point(const mods::Point& p, const mods::Point& origin) {
    return {static_cast<float>(p.x - origin.x), static_cast<float>(p.y - origin.y), static_cast<float>(p.z - origin.z)};
}

// The names a document's data-event-* attributes call: "done" of
// data-event-click="done(1)", "refresh" of data-event-click="refresh"
// (an assignment's name, before '=', is no call).
void scan_events(const std::string& text, std::set<std::string>& out) {
    for (auto at = text.find("data-event-"); at != std::string::npos; at = text.find("data-event-", at + 1)) {
        const auto equals = text.find('=', at);
        const auto quote = text.find_first_of("\"'", at);
        if (equals == std::string::npos || quote == std::string::npos || equals > quote) continue;
        const auto close = text.find(text[quote], quote + 1);
        if (close == std::string::npos) continue;
        const std::string expression = text.substr(quote + 1, close - quote - 1);
        for (std::size_t i = 0; i < expression.size();) {
            const char c = expression[i];
            if (c == '\'' || c == '"') {
                const auto end = expression.find(c, i + 1);
                i = end == std::string::npos ? expression.size() : end + 1;
                continue;
            }
            if (!(std::isalpha(static_cast<unsigned char>(c)) || c == '_')) {
                ++i;
                continue;
            }
            const bool member = i > 0 && expression[i - 1] == '.';
            std::size_t end = i;
            while (end < expression.size() && (std::isalnum(static_cast<unsigned char>(expression[end])) || expression[end] == '_')) ++end;
            const std::string name = expression.substr(i, end - i);
            std::size_t next = end;
            while (next < expression.size() && expression[next] == ' ') ++next;
            const char after = next < expression.size() ? expression[next] : '\0';
            if (!member && (after == '(' || after == ';' || after == '\0') && name != "true" && name != "false") out.insert(name);
            i = end;
        }
    }
}

// The theme linked first, unless the document links it itself; `extra`
// (a HUD's, a screen's sheet) right after it.
[[nodiscard]] std::string with_theme(const std::string& text, const std::string& extra) {
    const std::string more = extra.empty() ? std::string{} : R"(<link type="text/rcss" href="/openrts/)" + extra + R"("/>)";
    if (const auto linked = text.find("openrts/theme.rcss"); linked != std::string::npos) {
        const auto end = text.find('>', linked);
        if (end == std::string::npos || more.empty()) return text;
        return text.substr(0, end + 1) + more + text.substr(end + 1);
    }
    const std::string link = R"(<link type="text/rcss" href="/openrts/theme.rcss"/>)" + more;
    if (const auto head = text.find("<head>"); head != std::string::npos) return text.substr(0, head + 6) + link + text.substr(head + 6);
    if (const auto rml = text.find("<rml>"); rml != std::string::npos) return text.substr(0, rml + 5) + "<head>" + link + "</head>" + text.substr(rml + 5);
    return text;
}

using core::json5::Kind;
using core::json5::Value;

// A data model's member as JSON5 has it (mods' models are their tables):
// a scalar shows itself, an array or an object gives its items to
// data-for and its members by name ("s.Name", "list.size").
class JsonDefinition final : public Rml::VariableDefinition {
public:
    JsonDefinition() : Rml::VariableDefinition(Rml::DataVariableType::Scalar) {}

    bool Get(void* ptr, Rml::Variant& out) override {
        const auto& v = *static_cast<const Value*>(ptr);
        switch (v.kind) {
        case Kind::null: out = Rml::String{}; break;
        case Kind::boolean: out = v.boolean; break;
        case Kind::number:
            if (std::isfinite(v.number) && std::floor(v.number) == v.number && std::abs(v.number) < 9.0e15) out = static_cast<std::int64_t>(v.number);
            else out = v.number;
            break;
        case Kind::string: out = v.string; break;
        default: out = core::json5::write(v); break;
        }
        return true;
    }
    bool Set(void* ptr, const Rml::Variant& in) override {
        auto& v = *static_cast<Value*>(ptr);
        v = Value{};
        switch (in.GetType()) {
        case Rml::Variant::BOOL:
            v.kind = Kind::boolean;
            v.boolean = in.Get<bool>();
            break;
        case Rml::Variant::INT:
        case Rml::Variant::INT64:
        case Rml::Variant::UINT:
        case Rml::Variant::UINT64:
        case Rml::Variant::FLOAT:
        case Rml::Variant::DOUBLE:
            v.kind = Kind::number;
            v.number = in.Get<double>();
            break;
        default:
            v.kind = Kind::string;
            v.string = in.Get<Rml::String>();
            break;
        }
        return true;
    }
    int Size(void* ptr) override {
        const auto& v = *static_cast<const Value*>(ptr);
        if (v.is_array()) return static_cast<int>(v.items.size());
        if (v.is_object()) return static_cast<int>(v.members.size());
        return 0;
    }
    Rml::DataVariable Child(void* ptr, const Rml::DataAddressEntry& address) override {
        auto& v = *static_cast<Value*>(ptr);
        if (v.is_array()) {
            if (address.name == "size") return Rml::MakeLiteralIntVariable(static_cast<int>(v.items.size()));
            if (address.index >= 0 && address.index < static_cast<int>(v.items.size())) return Rml::DataVariable(this, &v.items[address.index]);
            return {};
        }
        if (v.is_object()) {
            for (auto it = v.members.rbegin(); it != v.members.rend(); ++it) {
                if (!address.name.empty() && it->first == address.name) return Rml::DataVariable(this, &it->second);
            }
            if (address.index >= 0 && address.index < static_cast<int>(v.members.size())) return Rml::DataVariable(this, &v.members[address.index].second);
            if (address.name == "size") return Rml::MakeLiteralIntVariable(static_cast<int>(v.members.size()));
        }
        return {};
    }
};

JsonDefinition json_definition;

// The keys a mod may bind: GLFW's (gamepad.hpp's names) and ImGui's.
struct KeyPair {
    int glfw;
    ImGuiKey imgui;
};
constexpr KeyPair other_keys[] = {
    {GLFW_KEY_SPACE, ImGuiKey_Space},           {GLFW_KEY_ENTER, ImGuiKey_Enter},
    {GLFW_KEY_TAB, ImGuiKey_Tab},               {GLFW_KEY_BACKSPACE, ImGuiKey_Backspace},
    {GLFW_KEY_INSERT, ImGuiKey_Insert},         {GLFW_KEY_DELETE, ImGuiKey_Delete},
    {GLFW_KEY_HOME, ImGuiKey_Home},             {GLFW_KEY_END, ImGuiKey_End},
    {GLFW_KEY_PAGE_UP, ImGuiKey_PageUp},        {GLFW_KEY_PAGE_DOWN, ImGuiKey_PageDown},
    {GLFW_KEY_UP, ImGuiKey_UpArrow},            {GLFW_KEY_DOWN, ImGuiKey_DownArrow},
    {GLFW_KEY_LEFT, ImGuiKey_LeftArrow},        {GLFW_KEY_RIGHT, ImGuiKey_RightArrow},
    {GLFW_KEY_MINUS, ImGuiKey_Minus},           {GLFW_KEY_EQUAL, ImGuiKey_Equal},
    {GLFW_KEY_COMMA, ImGuiKey_Comma},           {GLFW_KEY_PERIOD, ImGuiKey_Period},
    {GLFW_KEY_SLASH, ImGuiKey_Slash},           {GLFW_KEY_SEMICOLON, ImGuiKey_Semicolon},
    {GLFW_KEY_APOSTROPHE, ImGuiKey_Apostrophe}, {GLFW_KEY_LEFT_BRACKET, ImGuiKey_LeftBracket},
    {GLFW_KEY_RIGHT_BRACKET, ImGuiKey_RightBracket}, {GLFW_KEY_BACKSLASH, ImGuiKey_Backslash},
    {GLFW_KEY_GRAVE_ACCENT, ImGuiKey_GraveAccent}, {GLFW_KEY_KP_ADD, ImGuiKey_KeypadAdd},
    {GLFW_KEY_KP_SUBTRACT, ImGuiKey_KeypadSubtract}, {GLFW_KEY_KP_MULTIPLY, ImGuiKey_KeypadMultiply},
    {GLFW_KEY_KP_DIVIDE, ImGuiKey_KeypadDivide}, {GLFW_KEY_KP_DECIMAL, ImGuiKey_KeypadDecimal},
    {GLFW_KEY_KP_ENTER, ImGuiKey_KeypadEnter},  {GLFW_KEY_PAUSE, ImGuiKey_Pause},
};

[[nodiscard]] ImGuiKey imgui_key(const int glfw) {
    if (glfw >= GLFW_KEY_A && glfw <= GLFW_KEY_Z) return static_cast<ImGuiKey>(ImGuiKey_A + (glfw - GLFW_KEY_A));
    if (glfw >= GLFW_KEY_0 && glfw <= GLFW_KEY_9) return static_cast<ImGuiKey>(ImGuiKey_0 + (glfw - GLFW_KEY_0));
    if (glfw >= GLFW_KEY_F1 && glfw <= GLFW_KEY_F12) return static_cast<ImGuiKey>(ImGuiKey_F1 + (glfw - GLFW_KEY_F1));
    if (glfw >= GLFW_KEY_KP_0 && glfw <= GLFW_KEY_KP_9) return static_cast<ImGuiKey>(ImGuiKey_Keypad0 + (glfw - GLFW_KEY_KP_0));
    for (const auto& k : other_keys)
        if (k.glfw == glfw) return k.imgui;
    return ImGuiKey_None;
}

// Every key a binding may have, for the key changed by the next press.
[[nodiscard]] std::vector<KeyPair> all_keys() {
    std::vector<KeyPair> out;
    for (int k = GLFW_KEY_A; k <= GLFW_KEY_Z; ++k) out.push_back({k, imgui_key(k)});
    for (int k = GLFW_KEY_0; k <= GLFW_KEY_9; ++k) out.push_back({k, imgui_key(k)});
    for (int k = GLFW_KEY_F1; k <= GLFW_KEY_F12; ++k) out.push_back({k, imgui_key(k)});
    for (int k = GLFW_KEY_KP_0; k <= GLFW_KEY_KP_9; ++k) out.push_back({k, imgui_key(k)});
    for (const auto& k : other_keys) out.push_back(k);
    return out;
}

[[nodiscard]] int pad_mods() {
    const auto& io = ImGui::GetIO();
    return (io.KeyShift ? GLFW_MOD_SHIFT : 0) | (io.KeyCtrl ? GLFW_MOD_CONTROL : 0) | (io.KeyAlt ? GLFW_MOD_ALT : 0);
}

[[nodiscard]] int rml_mods() {
    const auto& io = ImGui::GetIO();
    return (io.KeyCtrl ? Rml::Input::KM_CTRL : 0) | (io.KeyShift ? Rml::Input::KM_SHIFT : 0) | (io.KeyAlt ? Rml::Input::KM_ALT : 0);
}

// 0xRRGGBBAA to ImGui's.
[[nodiscard]] ImU32 im_colour(const std::uint32_t rgba) {
    return IM_COL32((rgba >> 24) & 0xFF, (rgba >> 16) & 0xFF, (rgba >> 8) & 0xFF, rgba & 0xFF);
}

// An environment variable's text ("" none).
[[nodiscard]] std::string environment(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || !value) return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string{};
#endif
}

constexpr std::size_t debug_most = 32768;   // lines and labels kept at once (the oldest go)
constexpr std::size_t screens_drawn = 4096; // the largest side of a screen or window image, px
constexpr std::size_t forms_most = 64;      // a server's forms open at once here
constexpr double default_range = 200.0;     // m: a placed sound heard to

} // namespace

struct ModUi::Impl {
    enum class Kind : std::uint8_t { window, panel, hud, screen, form };

    struct Doc {
        std::uint64_t id{};
        Kind kind = Kind::window;
        mods::DocumentSpec spec;
        // The model's members: RmlUi points at them (a map's nodes stay put).
        std::map<std::string, Value> values;
        bool visible = true;
        std::uint64_t form{};
        bool closable = true;
        std::uint64_t car{};
        std::string surface;
        double rate = 0.0;
        std::uint64_t seen_frame = 0;
        double drawn_at = -1e9;
        // RmlUi's, made in RmlUi number `made_in`.
        std::uint64_t made_in = 0;
        bool failed = false;
        std::string context_name;
        Rml::Context* context = nullptr;
        Rml::ElementDocument* document = nullptr;
        Rml::DataModelConstructor model;
        Rml::DataModelHandle handle;
        std::set<std::string> bound, events;
        std::uint32_t target = 0, width = 0, height = 0;
        int x = 0, y = 0;
        std::shared_ptr<const renderer::GpuTexture> texture; // a screen's, the model renderer's
        std::vector<formats::CanvasCommand> canvas;          // its Draw
        // render.Target's: on no car of its own, shown over these images.
        bool is_target = false;
        struct Place {
            std::uint64_t car{}, object{};
            std::string surface;
        };
        std::vector<Place> places;
        bool hovered = false;
        bool down[3] = {false, false, false};
        std::string window;
    };

    struct Voice {
        audio::VoiceId voice{};
        double volume = 1.0;
        double range = 0.0;
        bool loop = false;
        std::optional<mods::Point> at;
        std::uint64_t car{};
    };

    struct Key {
        std::string mods_key, label, own;
        std::optional<PadTarget> target;
        bool told = false;
        bool told_game = false; // the journal said its key is the game's
    };

    struct Shape {
        bool label = false;
        mods::Point a, b;
        std::string text;
        std::uint32_t rgba = 0xFFFFFFFF;
        double until = 0.0; // ImGui's time; 0: this frame
    };

    struct Hint {
        std::string text;
        double until = 0.0;
    };

    std::map<std::uint64_t, std::unique_ptr<Doc>> docs;
    std::uint64_t next_doc = 1;
    std::uint64_t contexts_made = 0;
    std::vector<mods::UiEvent> events;
    std::vector<std::uint64_t> closed;
    std::vector<std::pair<net::v2::MessageType, net::Bytes>> form_out;
    std::function<std::shared_ptr<const core::Vfs>(const std::string&)> form_files;

    TrainDisplays* rml = nullptr;
    std::uint64_t generation = 0;
    std::vector<std::uint32_t> retired; // targets let go at the next frame (this frame's pictures may show them)
    ImVec2 view_size{1280.0f, 720.0f};
    std::uint64_t frame = 0;

    audio::AudioEngine* sound = nullptr;
    std::map<std::uint64_t, Voice> voices;
    std::uint64_t next_voice = 1;
    std::map<std::string, std::shared_ptr<const audio::AudioClip>> clips;

    std::map<std::string, Key> keys;
    std::vector<std::string> pressed;
    std::string waiting; // the key being changed (the next press)
    std::string waiting_note; // why the key last pressed for it was not taken
    bool typing = false; // a document's text field had the keyboard last frame

    std::vector<Shape> shapes;
    std::vector<Hint> hints;
    std::vector<std::string> boxes;

    std::optional<mods::CameraData> camera;
    glm::mat4 view_projection{1.0f};
    mods::Point origin{};
    std::function<std::vector<std::pair<std::uint64_t, mods::Point>>()> car_source;
    std::function<std::vector<std::pair<std::string, std::string>>()> cab_source;

    // The keys the game answers itself now: its own and the player's cab's.
    [[nodiscard]] std::vector<GameKey> game_keys() const {
        auto out = own_game_keys();
        if (cab_source) {
            auto cab = cab_game_keys(cab_source());
            out.insert(out.end(), std::make_move_iterator(cab.begin()), std::make_move_iterator(cab.end()));
        }
        return out;
    }
    // Checks: OPENRTS_MODS_CLICK=<seconds>:<x>:<y> clicks the screen at
    // that point once, that many seconds after the start, through ImGui's
    // input as the mouse would (the windows' order minded).
    int test_click_step = 0;
    std::optional<std::array<float, 3>> test_click = [] {
        std::array<float, 3> v{};
        const auto text = environment("OPENRTS_MODS_CLICK");
        if (text.empty() || std::sscanf(text.c_str(), "%f:%f:%f", &v[0], &v[1], &v[2]) != 3) return std::optional<std::array<float, 3>>{};
        return std::optional<std::array<float, 3>>{v};
    }();
    std::optional<std::vector<std::pair<std::uint64_t, mods::Point>>> car_places; // this frame's, once asked

    [[nodiscard]] bool alive() const { return rml && generation != 0 && TrainDisplays::live_generation() == generation; }
    [[nodiscard]] RmlRender* render() const { return alive() ? rml->rml_render() : nullptr; }

    [[nodiscard]] Doc* find(const std::uint64_t id) {
        const auto it = docs.find(id);
        return it == docs.end() ? nullptr : it->second.get();
    }

    [[nodiscard]] const std::vector<std::pair<std::uint64_t, mods::Point>>& cars() {
        if (!car_places) car_places = car_source ? car_source() : std::vector<std::pair<std::uint64_t, mods::Point>>{};
        return *car_places;
    }

    // RmlUi's things of a document let go (the document stays, made again when shown).
    void release(Doc& d) {
        const bool own = d.made_in != 0 && d.made_in == generation && alive();
        if (own && d.context) Rml::RemoveContext(d.context_name);
        if (own && d.target) retired.push_back(d.target);
        d.context = nullptr;
        d.document = nullptr;
        d.model = {};
        d.handle = {};
        d.bound.clear();
        d.events.clear();
        d.target = 0;
        d.width = d.height = 0;
        d.texture.reset();
        d.made_in = 0;
        d.hovered = false;
        d.down[0] = d.down[1] = d.down[2] = false;
    }

    void bind_value(Doc& d, const std::string& name) {
        if (!d.model || d.bound.contains(name)) return;
        auto& value = d.values[name];
        if (d.model.BindCustomDataVariable(name, Rml::DataVariable(&json_definition, &value))) d.bound.insert(name);
    }

    void bind_events(Doc& d, const std::string& text) {
        if (!d.model) return;
        std::set<std::string> names;
        scan_events(text, names);
        const std::uint64_t id = d.id;
        for (const auto& name : names) {
            if (!d.events.insert(name).second) continue;
            d.model.BindEventCallback(name, [this, id, name](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& arguments) {
                clicked(id, name, arguments);
            });
        }
    }

    // The document's fields by their names (a form's input, select, textarea).
    [[nodiscard]] static std::vector<std::pair<std::string, std::string>> fields(Doc& d) {
        std::vector<std::pair<std::string, std::string>> out;
        if (!d.document) return out;
        Rml::ElementList list;
        d.document->QuerySelectorAll(list, "input, select, textarea");
        for (auto* element : list) {
            auto* control = dynamic_cast<Rml::ElementFormControl*>(element);
            if (!control || !control->IsSubmitted()) continue;
            auto name = control->GetName();
            if (name.empty()) continue;
            auto value = control->GetValue();
            if (value.size() > 4096) value.resize(4096);
            out.emplace_back(std::move(name), std::move(value));
            if (out.size() >= 64) break;
        }
        return out;
    }

    void clicked(const std::uint64_t id, const std::string& name, const Rml::VariantList& arguments) {
        auto* d = find(id);
        if (!d) return;
        mods::UiEvent e{.document = id, .name = name};
        if (!arguments.empty()) {
            const auto& a = arguments[0];
            e.value = a.Get<Rml::String>();
            switch (a.GetType()) {
            case Rml::Variant::INT:
            case Rml::Variant::INT64:
            case Rml::Variant::UINT:
            case Rml::Variant::UINT64:
            case Rml::Variant::FLOAT:
            case Rml::Variant::DOUBLE: e.number = a.Get<double>(); break;
            default: break;
            }
        }
        e.values = fields(*d);
        if (d->kind == Kind::form) {
            net::v2::FormEvent out{.form = d->form, .name = e.name, .value = e.value, .values = std::move(e.values)};
            form_out.emplace_back(net::v2::MessageType::form_event, net::v2::encode(out));
            return;
        }
        if (events.size() < 4096) events.push_back(std::move(e));
    }

    [[nodiscard]] Rml::Vector2i layout_size(const Doc& d) const {
        if (d.kind == Kind::screen) return {static_cast<int>(d.spec.width), static_cast<int>(d.spec.height)};
        return {(std::max)(320, static_cast<int>(view_size.x)), (std::max)(240, static_cast<int>(view_size.y))};
    }

    // Made in RmlUi when it is there: the context, its data model, the document.
    bool build(Doc& d) {
        if (d.failed || !alive()) return false;
        if (d.context && d.made_in == generation) return true;
        release(d);
        auto* renderer = rml->rml_render();
        if (!renderer) return false;
        d.context_name = "mod_ui_" + std::to_string(++contexts_made);
        d.context = Rml::CreateContext(d.context_name, layout_size(d), renderer);
        if (!d.context) {
            fail(d, tr("RmlUi made no context"));
            return false;
        }
        d.made_in = generation;
        d.model = d.context->CreateDataModel("model", nullptr, true);
        // {{'key' | tr}}: the mod's texts, the player's language over Russian.
        auto texts = std::make_shared<std::map<std::string, std::string>>(d.spec.texts.begin(), d.spec.texts.end());
        d.model.RegisterTransformFunc("tr", [texts](const Rml::VariantList& arguments) -> Rml::Variant {
            if (arguments.empty()) return Rml::Variant(Rml::String{});
            const auto key = arguments[0].Get<Rml::String>();
            const auto it = texts->find(key);
            return Rml::Variant(it == texts->end() ? key : it->second);
        });
        for (auto& [name, value] : d.values) bind_value(d, name);
        bind_events(d, d.spec.text);
        d.handle = d.model.GetModelHandle();
        const std::string extra = d.kind == Kind::hud ? "hud.rcss" : d.kind == Kind::screen ? "screen.rcss" : "";
        d.document = d.context->LoadDocumentFromMemory(with_theme(d.spec.text, extra), "~mods/" + std::to_string(d.id) + "/" + d.spec.path);
        if (!d.document) {
            fail(d, tr("its RML did not load (the game's log has RmlUi's lines)"));
            return false;
        }
        if (d.spec.width > 0 && d.spec.height > 0) {
            d.document->SetProperty("width", std::to_string(d.spec.width) + "px");
            d.document->SetProperty("height", std::to_string(d.spec.height) + "px");
            d.document->SetProperty("box-sizing", "border-box");
        }
        d.document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
        return true;
    }

    void fail(Doc& d, const std::string& why) {
        std::cout << trf("mods: %s: the document %s was not made: %s", d.spec.mod.empty() ? tr("the server") : d.spec.mod.c_str(),
                         d.spec.path.c_str(), why.c_str())
                  << std::endl;
        release(d);
        d.failed = true;
    }

    // Laid out, its picture (re)made to its size, drawn into it: from the
    // document's corner (its place in the context), `whole` the context.
    void record(Doc& d, const bool whole) {
        auto* renderer = render();
        if (!renderer || !d.context || !d.document) return;
        const auto size = layout_size(d);
        if (d.context->GetDimensions() != size) d.context->SetDimensions(size);
        d.context->Update();
        int x = 0, y = 0, w = size.x, h = size.y;
        if (!whole) {
            const auto offset = d.document->GetAbsoluteOffset(Rml::BoxArea::Border);
            const auto box = d.document->GetBox().GetSize(Rml::BoxArea::Border);
            x = static_cast<int>(std::floor(offset.x));
            y = static_cast<int>(std::floor(offset.y));
            w = static_cast<int>(std::ceil(box.x + offset.x)) - x;
            h = static_cast<int>(std::ceil(box.y + offset.y)) - y;
        }
        w = std::clamp(w, 1, static_cast<int>(screens_drawn));
        h = std::clamp(h, 1, static_cast<int>(screens_drawn));
        if (!d.target || d.width != static_cast<std::uint32_t>(w) || d.height != static_cast<std::uint32_t>(h)) {
            if (d.target) retired.push_back(d.target);
            d.texture.reset();
            d.target = renderer->create_target(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1);
            d.width = d.target ? static_cast<std::uint32_t>(w) : 0;
            d.height = d.target ? static_cast<std::uint32_t>(h) : 0;
            if (!d.target) return;
        }
        d.x = x;
        d.y = y;
        renderer->begin(d.target, x, y);
        d.context->Render();
        if (!d.canvas.empty()) {
            const auto corner = d.document->GetAbsoluteOffset(Rml::BoxArea::Border);
            TrainDisplays::draw_mod_canvas(*d.context, d.canvas, whole ? 0.0f : corner.x, whole ? 0.0f : corner.y, static_cast<float>(size.x),
                                           static_cast<float>(size.y), "~mods/" + std::to_string(d.id) + "/client/");
        }
        renderer->end();
    }

    void close(const std::uint64_t id) {
        const auto it = docs.find(id);
        if (it == docs.end()) return;
        release(*it->second);
        docs.erase(it);
    }

    void set_value(Doc& d, const std::string& member, const Value& value) {
        d.values[member] = value;
        if (!d.model || d.made_in != generation || !alive()) return;
        bind_value(d, member);
        if (d.bound.contains(member)) d.handle.DirtyVariable(member);
    }

    // RmlUi's file reads of the mods' documents and pictures.
    [[nodiscard]] std::optional<std::string> read(const std::string& path) {
        const auto name = lower(path);
        if (name == "openrts/theme.rcss") return mods_theme_rcss();
        if (name == "openrts/hud.rcss") return hud_rcss;
        if (name == "openrts/screen.rcss") return screen_rcss;
        if (path.rfind("~mods/", 0) != 0) return std::nullopt;
        const auto slash = path.find('/', 6);
        if (slash == std::string::npos) return std::nullopt;
        std::uint64_t id = 0;
        try {
            id = std::stoull(path.substr(6, slash - 6));
        } catch (...) {
            return std::nullopt;
        }
        const auto* d = find(id);
        if (!d || !d->spec.files) return std::nullopt;
        const auto file = core::VirtualPath::parse(path.substr(slash + 1));
        if (!file) return std::nullopt;
        return d->spec.files->read(*file);
    }

    // Each car's screens over the images of its shape (TrainDisplays' hook).
    void screens_of(const std::uint32_t car, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                    std::vector<renderer::TextureOverride>& out) {
        overrides_of(car, 0, model, renderer, out);
    }

    // A world object's (render.Target's ShowOn on it).
    void object_screens_of(const std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                           std::vector<renderer::TextureOverride>& out) {
        overrides_of(0, object, model, renderer, out);
    }

    // The screens and targets over the images of a car's model (`car`) or a
    // world object's (`object`).
    void overrides_of(const std::uint64_t car, const std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                      std::vector<renderer::TextureOverride>& out) {
        const auto* rig = model.rig();
        for (auto& [id, slot] : docs) {
            auto& d = *slot;
            if (d.kind != Kind::screen || !d.visible) continue;
            const auto shown_on = [&](const std::string& image) {
                if (!d.is_target) return object == 0 && d.car == car && image == d.surface;
                return std::any_of(d.places.begin(), d.places.end(), [&](const Doc::Place& p) {
                    return p.car == car && p.object == object && p.surface == image;
                });
            };
            if (!d.is_target ? (object != 0 || d.car != car)
                          : std::none_of(d.places.begin(), d.places.end(),
                                         [&](const Doc::Place& p) { return p.car == car && p.object == object; }))
                continue;
            d.seen_frame = frame;
            if (!d.target || !rig || !alive()) continue;
            for (std::size_t i = 0; i < rig->images.size(); ++i) {
                const auto& name = rig->images[i];
                const auto cut = name.find_last_of("/\\");
                if (!shown_on(lower(cut == std::string::npos ? name : name.substr(cut + 1)))) continue;
                if (!d.texture) d.texture = renderer.wrap_texture(rml->rml_render()->target_view(d.target));
                out.push_back({.image = static_cast<std::uint32_t>(i), .texture = d.texture});
            }
        }
    }

    [[nodiscard]] bool any_screens() const {
        return std::any_of(docs.begin(), docs.end(), [](const auto& d) { return d.second->kind == Kind::screen; });
    }

    // A point of the world on the screen (the game's view), none behind the eye.
    [[nodiscard]] std::optional<ImVec2> on_screen(const mods::Point& p, const ui::GameView& view) const {
        const auto clip = view_projection * glm::vec4(scene_point(p, origin), 1.0f);
        if (clip.w <= 0.05f) return std::nullopt;
        const float nx = clip.x / clip.w, ny = clip.y / clip.w;
        return ImVec2{view.pos.x + (nx * 0.5f + 0.5f) * view.size.x, view.pos.y + (0.5f - ny * 0.5f) * view.size.y};
    }

    void update_voices() {
        if (!sound) return;
        const auto listener = camera ? std::optional<mods::Point>(camera->position) : std::nullopt;
        for (auto it = voices.begin(); it != voices.end();) {
            auto& v = it->second;
            if (!sound->playing(v.voice) && !v.loop) {
                it = voices.erase(it);
                continue;
            }
            std::optional<mods::Point> at = v.at;
            if (v.car) {
                at.reset();
                for (const auto& [car, place] : cars())
                    if (car == v.car) at = place;
                if (!at) { // the car is gone
                    sound->stop(v.voice);
                    it = voices.erase(it);
                    continue;
                }
            }
            double gain = v.volume;
            glm::vec3 position{0.0f};
            if (at) {
                position = scene_point(*at, origin);
                if (listener) {
                    const double dx = at->x - listener->x, dy = at->y - listener->y, dz = at->z - listener->z;
                    const double share = 1.0 - std::sqrt(dx * dx + dy * dy + dz * dz) / (v.range > 0.0 ? v.range : default_range);
                    gain *= share > 0.0 ? share * share : 0.0;
                }
            }
            sound->set(v.voice, static_cast<float>(gain), 1.0f, position);
            ++it;
        }
    }

    void retarget_key(const std::string& id, Key& k) {
        const auto& text = k.own.empty() ? k.mods_key : k.own;
        k.target.reset();
        if (const auto t = parse_pad_target(text); t && t->kind == PadTarget::Kind::key && imgui_key(t->code) != ImGuiKey_None) {
            k.target = *t;
        } else if (!k.told) {
            k.told = true;
            std::cout << trf("mods: the key %s of %s is not one the game knows; the Scripts window can give it another", text.c_str(), id.c_str())
                      << std::endl;
        }
    }

    // A document's window (or a HUD's picture) and the player's mouse and keys to it.
    void show(Doc& d, const ui::GameView& view) {
        auto* renderer = render();
        if (!renderer || !d.target || !d.width) return;
        const auto texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(renderer->target_view(d.target)));
        const ImVec2 size{static_cast<float>(d.width), static_cast<float>(d.height)};
        if (d.kind == Kind::hud) {
            const ImVec2 at{view.pos.x + static_cast<float>(d.x), view.pos.y + static_cast<float>(d.y)};
            ui::game_background()->AddImage(texture, at, {at.x + size.x, at.y + size.y});
            return;
        }
        if (d.window.empty()) {
            // Its place kept by ImGui between runs: by the mod and the document.
            std::string base = "###mods/" + (d.spec.mod.empty() ? std::string("server") : d.spec.mod) + "/" + d.spec.path;
            int same = 0;
            for (const auto& [id, other] : docs)
                if (other.get() != &d && other->window.rfind(base, 0) == 0) ++same;
            d.window = base + "/" + std::to_string(same);
        }
        std::string title = d.spec.title;
        if (title.empty() && d.document) title = d.document->GetTitle();
        if (title.empty()) title = d.spec.path;
        // First placed in a cascade, each window a little off the one before.
        int order = 0;
        for (const auto& [id, other] : docs)
            if (id < d.id && other->kind == d.kind) ++order;
        const float step = 28.0f * static_cast<float>(order % 6);
        if (d.kind == Kind::panel) {
            ImGui::SetNextWindowPos({view.pos.x + view.size.x - 20.0f - step, view.pos.y + 60.0f + step}, ImGuiCond_FirstUseEver, {1.0f, 0.0f});
        } else {
            const auto centre = view.at(d.kind == Kind::form ? 0.4f : 0.5f, 0.45f);
            ImGui::SetNextWindowPos({centre.x + step, centre.y + step}, ImGuiCond_FirstUseEver, {0.5f, 0.5f});
        }
        ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse;
        if (d.kind == Kind::panel) flags |= ImGuiWindowFlags_NoTitleBar;
        bool open = true;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
        const bool shown = ImGui::Begin((title + d.window).c_str(), d.closable && d.kind != Kind::panel ? &open : nullptr, flags);
        ImGui::PopStyleVar();
        bool hovered = false, focused = false;
        ImVec2 corner{};
        if (shown) {
            const ImVec2 most{view.size.x * 0.9f, view.size.y * 0.85f};
            const ImVec2 seen{(std::min)(size.x, most.x), (std::min)(size.y, most.y)};
            const bool scrolls = seen.x < size.x || seen.y < size.y;
            if (scrolls) ImGui::BeginChild("##document", seen, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
            corner = ImGui::GetCursorScreenPos();
            ImGui::Image(texture, size);
            ImGui::SetCursorScreenPos(corner);
            ImGui::InvisibleButton("##input", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
            hovered = ImGui::IsItemHovered();
            if (scrolls) ImGui::EndChild();
            focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        }
        ImGui::End();
        if (!open) {
            // His closing: a mod's document hidden (its Closed), a form gone (the server told).
            if (d.kind == Kind::form) {
                form_out.emplace_back(net::v2::MessageType::form_closed, net::v2::encode(net::v2::FormClosed{.form = d.form}));
                d.visible = false;
                return;
            }
            d.visible = false;
            closed.push_back(d.id);
            return;
        }
        if (!d.context) return;
        const auto& io = ImGui::GetIO();
        const int mods = rml_mods();
        const int px = static_cast<int>(io.MousePos.x - corner.x) + d.x, py = static_cast<int>(io.MousePos.y - corner.y) + d.y;
        const bool held = d.down[0] || d.down[1] || d.down[2];
        if (hovered || held) {
            d.context->ProcessMouseMove(px, py, mods);
            d.hovered = true;
        } else if (d.hovered) {
            d.context->ProcessMouseLeave();
            d.hovered = false;
        }
        for (int b = 0; b < 3; ++b) {
            if (hovered && ImGui::IsMouseClicked(b)) {
                d.context->ProcessMouseButtonDown(b, mods);
                d.down[b] = true;
            }
            if (d.down[b] && ImGui::IsMouseReleased(b)) {
                d.context->ProcessMouseButtonUp(b, mods);
                d.down[b] = false;
            }
        }
        if (hovered && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) d.context->ProcessMouseWheel(Rml::Vector2f{-io.MouseWheelH, -io.MouseWheel}, mods);
        // Typing into its field: the keys its, not the game's.
        auto* focus = d.context->GetFocusElement();
        const auto tag = focus ? focus->GetTagName() : Rml::String{};
        if (focused && (tag == "input" || tag == "textarea" || tag == "select")) {
            auto& keys_io = ImGui::GetIO();
            for (const ImWchar c : keys_io.InputQueueCharacters)
                if (c >= 32) d.context->ProcessTextInput(static_cast<Rml::Character>(c));
            constexpr std::pair<ImGuiKey, Rml::Input::KeyIdentifier> editing[] = {
                {ImGuiKey_Backspace, Rml::Input::KI_BACK},   {ImGuiKey_Delete, Rml::Input::KI_DELETE},  {ImGuiKey_LeftArrow, Rml::Input::KI_LEFT},
                {ImGuiKey_RightArrow, Rml::Input::KI_RIGHT}, {ImGuiKey_UpArrow, Rml::Input::KI_UP},     {ImGuiKey_DownArrow, Rml::Input::KI_DOWN},
                {ImGuiKey_Home, Rml::Input::KI_HOME},        {ImGuiKey_End, Rml::Input::KI_END},        {ImGuiKey_Enter, Rml::Input::KI_RETURN},
                {ImGuiKey_KeypadEnter, Rml::Input::KI_NUMPADENTER}, {ImGuiKey_Tab, Rml::Input::KI_TAB},
            };
            for (const auto& [key, identifier] : editing) {
                if (ImGui::IsKeyPressed(key, true)) d.context->ProcessKeyDown(identifier, mods);
                if (ImGui::IsKeyReleased(key)) d.context->ProcessKeyUp(identifier, mods);
            }
            keys_io.WantCaptureKeyboard = true;
            keys_io.WantTextInput = true;
            typing = true;
        }
    }

    void draw_debug(const ui::GameView& view, const double now) {
        if (shapes.empty()) return;
        auto* list = ui::game_background();
        for (const auto& s : shapes) {
            if (s.label) {
                if (const auto at = on_screen(s.a, view)) list->AddText(*at, im_colour(s.rgba), s.text.c_str());
                continue;
            }
            // The line's part before the eye.
            auto a = view_projection * glm::vec4(scene_point(s.a, origin), 1.0f);
            auto b = view_projection * glm::vec4(scene_point(s.b, origin), 1.0f);
            constexpr float least = 0.05f;
            if (a.w <= least && b.w <= least) continue;
            if (a.w <= least) a = b + (a - b) * ((b.w - least) / (b.w - a.w));
            else if (b.w <= least) b = a + (b - a) * ((a.w - least) / (a.w - b.w));
            const auto put = [&](const glm::vec4& c) {
                return ImVec2{view.pos.x + (c.x / c.w * 0.5f + 0.5f) * view.size.x, view.pos.y + (0.5f - c.y / c.w * 0.5f) * view.size.y};
            };
            list->AddLine(put(a), put(b), im_colour(s.rgba), 2.0f);
        }
        std::erase_if(shapes, [now](const Shape& s) { return s.until <= now; });
    }

    void draw_messages(const ui::GameView& view, const double now) {
        std::erase_if(hints, [now](const Hint& h) { return h.until <= now; });
        if (!hints.empty()) {
            ImGui::SetNextWindowPos({view.at(0.5f, 0.0f).x, view.pos.y + 70.0f}, ImGuiCond_Always, {0.5f, 0.0f});
            ImGui::SetNextWindowBgAlpha(0.85f);
            ImGui::SetNextWindowSizeConstraints({120.0f, 0.0f}, {(std::min)(640.0f, view.size.x * 0.8f), view.size.y * 0.5f});
            ImGui::Begin("##mod_hints", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
                             | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (std::min)(600.0f, view.size.x * 0.75f));
            for (const auto& h : hints) ImGui::TextUnformatted(h.text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::End();
        }
        if (!boxes.empty()) {
            ImGui::SetNextWindowPos(view.at(0.5f, 0.4f), ImGuiCond_Appearing, {0.5f, 0.5f});
            ImGui::SetNextWindowSizeConstraints({240.0f, 0.0f}, {(std::min)(560.0f, view.size.x * 0.8f), view.size.y * 0.7f});
            ImGui::Begin(tr("Message of a script mod###mod_box"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (std::min)(520.0f, view.size.x * 0.75f));
            ImGui::TextUnformatted(boxes.front().c_str());
            ImGui::PopTextWrapPos();
            if (boxes.size() > 1) ui::wrapped_hint(trf("%zu more after this one", boxes.size() - 1).c_str());
            if (ImGui::Button(tr("OK, close the message"))) boxes.erase(boxes.begin());
            ImGui::End();
        }
    }

    void detect_keys() {
        if (!waiting.empty()) return;
        const auto& io = ImGui::GetIO();
        if (typing || io.WantCaptureKeyboard || io.WantTextInput) return;
        const int mods = pad_mods();
        std::optional<std::vector<GameKey>> game; // read only when a mod's key is pressed
        for (auto& [id, k] : keys) {
            if (!k.target || k.target->mods != mods) continue;
            if (!ImGui::IsKeyPressed(imgui_key(k.target->code), false)) continue;
            // The game's own key goes first: the mod's is not run on it.
            if (!game) game = game_keys();
            if (const auto* hit = game_key_hit(*game, k.target->code, mods)) {
                if (!k.told_game) {
                    k.told_game = true;
                    std::cout << trf("mods: the key %s of %s is the game's (%s): the game's goes first; the Scripts window can give it another",
                                     pad_target_name(*k.target).c_str(), id.c_str(), hit->what.c_str())
                              << std::endl;
                }
                continue;
            }
            if (pressed.size() < 256) pressed.push_back(id);
        }
    }
};

ModUi::ModUi() : impl_(std::make_unique<Impl>()) {}

ModUi::~ModUi() {
    auto& i = *impl_;
    for (auto& [id, d] : i.docs) i.release(*d);
    if (i.sound)
        for (const auto& [id, v] : i.voices) i.sound->stop(v.voice);
    if (i.alive()) {
        if (auto* r = i.rml->rml_render())
            for (const auto target : i.retired) r->release_target(target);
        i.rml->set_mod_hooks({}, {}, {});
        i.rml->set_mod_object_screens({});
    }
}

void ModUi::begin_frame(Frame frame) {
    auto& i = *impl_;
    ++i.frame;
    i.car_places.reset();
    i.car_source = std::move(frame.cars);
    i.sound = frame.sound;
    i.cab_source = std::move(frame.cab_keys);
    // Another RmlUi (another route, the device lost): what was made in the
    // old one went with it; made again in this one as shown.
    if (frame.rml && frame.rml->generation() != i.generation) {
        for (auto& [id, d] : i.docs) {
            d->made_in = 0;
            i.release(*d);
        }
        i.retired.clear();
        i.generation = frame.rml->generation();
        Impl* self = &i;
        frame.rml->set_mod_hooks([self](const std::string& path) { return self->read(path); },
                                 [self](const std::uint32_t car, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                                        std::vector<renderer::TextureOverride>& out) { self->screens_of(car, model, renderer, out); },
                                 [self] { return self->any_screens(); });
        frame.rml->set_mod_object_screens([self](const std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                                                 std::vector<renderer::TextureOverride>& out) { self->object_screens_of(object, model, renderer, out); });
    }
    i.rml = frame.rml;
    if (auto* r = i.render()) {
        for (const auto target : i.retired) r->release_target(target);
    }
    i.retired.clear();
    i.update_voices();
}

void ModUi::set_form_files(std::function<std::shared_ptr<const core::Vfs>(const std::string&)> files) {
    impl_->form_files = std::move(files);
}

void ModUi::set_camera(const std::optional<mods::CameraData>& camera, const glm::mat4& view_projection, const mods::Point& origin) {
    auto& i = *impl_;
    i.camera = camera;
    i.view_projection = view_projection;
    i.origin = origin;
}

void ModUi::draw() {
    auto& i = *impl_;
    const auto view = ui::game_view();
    if (view.size.x > 0.0f && view.size.y > 0.0f) i.view_size = view.size;
    const double now = ImGui::GetTime();
    i.detect_keys();
    i.typing = false;
    if (i.test_click && i.test_click_step == 0 && now >= (*i.test_click)[0]) {
        ImGui::GetIO().AddMousePosEvent((*i.test_click)[1], (*i.test_click)[2]);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        i.test_click_step = 1;
    } else if (i.test_click && i.test_click_step >= 1 && ++i.test_click_step == 4) {
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        std::cout << trf("mods: a check's click at %d, %d", static_cast<int>((*i.test_click)[1]), static_cast<int>((*i.test_click)[2])) << std::endl;
        i.test_click.reset();
    }
    for (auto& [id, slot] : i.docs) {
        auto& d = *slot;
        if (!d.visible) continue;
        if (d.kind == Impl::Kind::screen) {
            // Drawn while its car is seen, at most Rate times a second.
            const bool seen = d.seen_frame + 2 >= i.frame || !d.target;
            if (!seen || !i.build(d)) continue;
            if (d.rate > 0.0 && now - d.drawn_at < 1.0 / d.rate - 1e-4) continue;
            d.drawn_at = now;
            i.record(d, true);
            continue;
        }
        if (!i.build(d)) continue;
        i.show(d, view); // last frame's picture, the input to it
        if (d.visible) i.record(d, false);
    }
    // A form the player closed: gone once its window is no more drawn.
    for (auto it = i.docs.begin(); it != i.docs.end();) {
        if (it->second->kind == Impl::Kind::form && !it->second->visible) {
            i.release(*it->second);
            it = i.docs.erase(it);
        } else {
            ++it;
        }
    }
    i.draw_debug(view, now);
    i.draw_messages(view, now);
}

void ModUi::form_open(const net::v2::FormOpen& form) {
    auto& i = *impl_;
    std::size_t forms = 0;
    for (const auto& [id, d] : i.docs)
        if (d->kind == Impl::Kind::form) ++forms;
    if (forms >= forms_most) {
        std::cout << trf("mods: the server opened more than %zu forms at once; form %llu is not shown", forms_most,
                         static_cast<unsigned long long>(form.form))
                  << std::endl;
        i.form_out.emplace_back(net::v2::MessageType::form_closed, net::v2::encode(net::v2::FormClosed{.form = form.form}));
        return;
    }
    auto d = std::make_unique<Impl::Doc>();
    d->id = i.next_doc++;
    d->kind = Impl::Kind::form;
    d->form = form.form;
    d->closable = form.closable;
    d->spec.mod = form.mod;
    d->spec.path = form.source.empty() ? std::string("form.rml") : form.source;
    d->spec.text = form.document;
    d->spec.title = form.title;
    d->spec.width = form.width;
    d->spec.height = form.height;
    d->spec.servers = true;
    if (!form.mod.empty() && i.form_files) d->spec.files = i.form_files(form.mod);
    if (const auto parsed = core::json5::parse(form.model); parsed.ok() && parsed.value->is_object()) {
        for (auto& [name, value] : parsed.value->members) d->values[name] = value;
    }
    i.docs.emplace(d->id, std::move(d));
}

void ModUi::form_model(const net::v2::FormModel& model) {
    auto& i = *impl_;
    for (auto& [id, d] : i.docs) {
        if (d->kind != Impl::Kind::form || d->form != model.form) continue;
        const auto parsed = core::json5::parse(model.model);
        if (!parsed.ok() || !parsed.value->is_object()) return;
        for (const auto& [name, value] : parsed.value->members) i.set_value(*d, name, value);
        return;
    }
}

void ModUi::form_close(const std::uint64_t form) {
    auto& i = *impl_;
    for (const auto& [id, d] : i.docs) {
        if (d->kind == Impl::Kind::form && d->form == form) {
            i.close(id);
            return;
        }
    }
}

std::vector<std::pair<net::v2::MessageType, net::Bytes>> ModUi::take_form_messages() {
    return std::exchange(impl_->form_out, {});
}

void ModUi::forms_gone() {
    auto& i = *impl_;
    std::vector<std::uint64_t> gone;
    for (const auto& [id, d] : i.docs)
        if (d->kind == Impl::Kind::form) gone.push_back(id);
    for (const auto id : gone) i.close(id);
}

std::vector<ModUi::KeyInfo> ModUi::keys() const {
    std::vector<KeyInfo> out;
    for (const auto& [id, k] : impl_->keys) out.push_back({.id = id, .label = k.label, .key = k.own.empty() ? k.mods_key : k.own, .own = !k.own.empty()});
    return out;
}

void ModUi::set_own_key(const std::string& id, const std::string& key) {
    auto& i = *impl_;
    remember("mod_key_" + id, key);
    const auto it = i.keys.find(id);
    if (it == i.keys.end()) return;
    it->second.own = key;
    it->second.told = false;
    it->second.told_game = false;
    i.retarget_key(id, it->second);
}

void ModUi::draw_keys() {
    auto& i = *impl_;
    if (i.keys.empty()) return;
    ImGui::SeparatorText(tr("The mods' keys"));
    ui::wrapped_hint(tr("A key a mod asked for; yours instead is kept in your openRTS folder. A key the game uses itself stays the game's: "
                        "the mod's does not work on it until you give it another."));
    const auto game = i.game_keys();
    // The key being changed: the next one pressed (Esc leaves it as it was;
    // one of the game's is not taken).
    if (!i.waiting.empty()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            i.waiting.clear();
            i.waiting_note.clear();
        } else {
            for (const auto& k : all_keys()) {
                if (!ImGui::IsKeyPressed(k.imgui, false)) continue;
                const PadTarget target{.kind = PadTarget::Kind::key, .code = k.glfw, .mods = pad_mods()};
                if (const auto* hit = game_key_hit(game, k.glfw, target.mods)) {
                    i.waiting_note = trf("%s is the game's: %s. Press another.", pad_target_name(target).c_str(), hit->what.c_str());
                    break;
                }
                i.waiting_note.clear();
                set_own_key(std::exchange(i.waiting, {}), pad_target_name(target));
                break;
            }
        }
    }
    // A row each: what it does, its key, the buttons (they wrap to a row
    // of their own in a narrow window).
    for (auto& [id, k] : i.keys) {
        ImGui::PushID(id.c_str());
        ImGui::Spacing();
        ui::wrapped_text((k.label.empty() ? id : k.label).c_str());
        const auto& shown = k.own.empty() ? k.mods_key : k.own;
        ui::wrapped_text((k.own.empty() ? trf("Key: %s", shown.c_str()) : trf("Key: %s (yours; the mod's: %s)", shown.c_str(), k.mods_key.c_str())).c_str());
        if (!k.target) {
            ui::wrapped_hint(tr("not a key the game knows"));
        } else if (const auto* hit = game_key_hit(game, k.target->code, k.target->mods)) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 190, 90, 255));
            ui::wrapped_text(trf("Taken by the game: %s. The mod's key does not work; give it another.", hit->what.c_str()).c_str());
            ImGui::PopStyleColor();
        }
        const bool asking = i.waiting == id;
        if (ImGui::Button(asking ? tr("Press the new key (Esc: leave it)") : tr("Give it another key"))) {
            i.waiting = asking ? std::string{} : id;
            i.waiting_note.clear();
        }
        if (asking && !i.waiting_note.empty()) ui::wrapped_text(i.waiting_note.c_str());
        if (!k.own.empty()) {
            ui::same_line_for(tr("Back to the mod's key"));
            if (ImGui::Button(tr("Back to the mod's key"))) set_own_key(id, {});
        }
        ui::wrapped_hint(id.c_str());
        ImGui::PopID();
    }
}

std::size_t ModUi::documents() const noexcept {
    return impl_->docs.size();
}

std::uint64_t ModUi::open(const mods::DocumentSpec& spec, std::string& error) {
    auto& i = *impl_;
    auto d = std::make_unique<Impl::Doc>();
    d->id = i.next_doc++;
    d->kind = spec.kind == "panel" ? Impl::Kind::panel : spec.kind == "hud" ? Impl::Kind::hud : Impl::Kind::window;
    d->spec = spec;
    d->visible = spec.visible;
    if (spec.model.is_object())
        for (const auto& [name, value] : spec.model.members) d->values[name] = value;
    auto* doc = d.get();
    i.docs.emplace(d->id, std::move(d));
    // Made now when RmlUi is there: its elements are there for the mod at once.
    if (i.alive() && !i.build(*doc)) {
        error = tr("its RML did not load (the game's log has RmlUi's lines)");
        i.close(doc->id);
        return 0;
    }
    return doc->id;
}

std::uint64_t ModUi::open_screen(const mods::ScreenSpec& spec, std::string& error) {
    auto& i = *impl_;
    if (spec.document.width == 0 || spec.document.height == 0 || spec.document.width > screens_drawn || spec.document.height > screens_drawn) {
        error = tr("a screen's size is from 1 to 4096 px each way");
        return 0;
    }
    auto d = std::make_unique<Impl::Doc>();
    d->id = i.next_doc++;
    d->kind = Impl::Kind::screen;
    d->spec = spec.document;
    d->car = spec.target ? 0 : spec.car;
    d->is_target = spec.target;
    d->surface = lower(spec.surface);
    d->rate = spec.rate;
    if (spec.document.model.is_object())
        for (const auto& [name, value] : spec.document.model.members) d->values[name] = value;
    auto* doc = d.get();
    i.docs.emplace(d->id, std::move(d));
    if (i.alive() && !i.build(*doc)) {
        error = tr("its RML did not load (the game's log has RmlUi's lines)");
        i.close(doc->id);
        return 0;
    }
    return doc->id;
}

void ModUi::set_model(const std::uint64_t document, const std::string& member, const core::json5::Value& value) {
    auto& i = *impl_;
    if (auto* d = i.find(document)) i.set_value(*d, member, value);
}

void ModUi::set_visible(const std::uint64_t document, const bool visible) {
    if (auto* d = impl_->find(document)) d->visible = visible;
}

void ModUi::close(const std::uint64_t document) {
    impl_->close(document);
}

void ModUi::set_canvas(const std::uint64_t document, std::vector<formats::CanvasCommand> commands) {
    auto* d = impl_->find(document);
    if (!d) return;
    d->canvas = std::move(commands);
    d->drawn_at = -1e9; // a screen's: drawn anew at once, whatever its Rate
}

void ModUi::place(const std::uint64_t document, const std::uint64_t car, const std::uint64_t object, const std::string& surface, const bool on) {
    auto* d = impl_->find(document);
    if (!d || !d->is_target) return;
    const auto folded = lower(surface);
    std::erase_if(d->places, [&](const Impl::Doc::Place& p) {
        return p.car == car && p.object == object && (folded.empty() || p.surface == folded);
    });
    if (on && !folded.empty()) d->places.push_back({.car = car, .object = object, .surface = folded});
}

std::optional<std::string> ModUi::element(const std::uint64_t document, const std::string& id) {
    auto& i = *impl_;
    auto* d = i.find(document);
    if (!d || !i.build(*d) || !d->document) return std::nullopt;
    auto* e = d->document->GetElementById(id);
    if (!e) return std::nullopt;
    return e->GetInnerRML();
}

bool ModUi::set_element(const std::uint64_t document, const std::string& id, const std::string& what, const std::string& name,
                        const std::string& value) {
    auto& i = *impl_;
    auto* d = i.find(document);
    if (!d || !i.build(*d) || !d->document) return false;
    auto* e = d->document->GetElementById(id);
    if (!e) return false;
    if (what == "InnerRml") {
        i.bind_events(*d, value);
        e->SetInnerRML(value);
    } else if (what == "Class") {
        e->SetClass(name, value == "1");
    } else if (what == "Attribute") {
        e->SetAttribute(name, value);
    } else if (what == "Focus") {
        e->Focus();
    } else {
        return false;
    }
    return true;
}

std::vector<mods::UiEvent> ModUi::take_events() {
    return std::exchange(impl_->events, {});
}

std::vector<std::uint64_t> ModUi::take_closed() {
    return std::exchange(impl_->closed, {});
}

void ModUi::message(const std::string& text, const std::string& kind) {
    auto& i = *impl_;
    if (kind == "box") {
        if (i.boxes.size() < 16) i.boxes.push_back(text);
    } else if (kind == "hint") {
        i.hints.push_back({.text = text, .until = ImGui::GetTime() + 6.0});
        if (i.hints.size() > 4) i.hints.erase(i.hints.begin());
    } else {
        std::cout << text << std::endl;
    }
}

std::uint64_t ModUi::play(const mods::SoundSpec& spec, std::string& error) {
    auto& i = *impl_;
    if (!i.sound) {
        error = tr("the game's sound is off");
        return 0;
    }
    const auto path = core::VirtualPath::parse(spec.path);
    if (!path || !spec.files) {
        error = trf("no sound file %s", spec.path.c_str());
        return 0;
    }
    const auto key = std::to_string(reinterpret_cast<std::uintptr_t>(spec.files.get())) + "|" + path->key();
    auto& clip = i.clips[key];
    if (!clip) {
        std::string why;
        clip = audio::load_clip(*spec.files, *path, &why);
        if (!clip) {
            i.clips.erase(key);
            error = trf("the sound %s was not read: %s", spec.path.c_str(), why.c_str());
            return 0;
        }
        if (i.clips.size() > 64) {
            auto keep = clip;
            i.clips.clear();
            i.clips[key] = keep;
        }
    }
    const bool placed = spec.at || spec.car;
    const auto voice = i.sound->play(i.clips[key], spec.loop ? audio::VoicePlayback::loop : audio::VoicePlayback::once,
                                     placed ? audio::VoiceSpace::panned : audio::VoiceSpace::flat);
    if (voice == 0) {
        error = tr("the game has no voice free for it now");
        return 0;
    }
    i.sound->set_category(voice, audio::SoundCategory::surroundings);
    const auto id = i.next_voice++;
    i.voices[id] = {.voice = voice, .volume = spec.volume, .range = spec.range, .loop = spec.loop, .at = spec.at, .car = spec.car};
    i.update_voices();
    return id;
}

bool ModUi::playing(const std::uint64_t sound) const {
    const auto& i = *impl_;
    const auto it = i.voices.find(sound);
    return it != i.voices.end() && i.sound && i.sound->playing(it->second.voice);
}

void ModUi::set_volume(const std::uint64_t sound, const double volume) {
    auto& i = *impl_;
    if (const auto it = i.voices.find(sound); it != i.voices.end()) it->second.volume = volume;
}

void ModUi::stop(const std::uint64_t sound) {
    auto& i = *impl_;
    const auto it = i.voices.find(sound);
    if (it == i.voices.end()) return;
    if (i.sound) i.sound->stop(it->second.voice);
    i.voices.erase(it);
}

void ModUi::bind(const std::string& id, const std::string& key, const std::string& label) {
    auto& i = *impl_;
    auto& k = i.keys[id];
    k.mods_key = key;
    k.label = label;
    k.own = remembered("mod_key_" + id).value_or(std::string{});
    k.told = false;
    i.retarget_key(id, k);
}

void ModUi::unbind(const std::string& id) {
    auto& i = *impl_;
    i.keys.erase(id);
    if (i.waiting == id) i.waiting.clear();
}

std::string ModUi::key_of(const std::string& id) const {
    const auto it = impl_->keys.find(id);
    if (it == impl_->keys.end()) return {};
    return it->second.own.empty() ? it->second.mods_key : it->second.own;
}

std::vector<std::string> ModUi::take_pressed() {
    return std::exchange(impl_->pressed, {});
}

std::optional<std::uint64_t> ModUi::car_under_cursor() const {
    // The car whose centre is nearest the mouse on the screen, within
    // some 12 m of it there (the cars' outlines are the renderer's).
    auto& i = *impl_;
    if (!i.camera) return std::nullopt;
    const auto view = ui::game_view();
    const auto mouse = ImGui::GetIO().MousePos;
    const float focal = view.size.y / (2.0f * std::tan(static_cast<float>(i.camera->fov) * 0.5f * 3.14159265f / 180.0f));
    std::optional<std::uint64_t> best;
    float best_share = 1.0f;
    for (const auto& [car, place] : i.cars()) {
        const auto clip = i.view_projection * glm::vec4(scene_point(place, i.origin), 1.0f);
        if (clip.w <= 0.5f) continue;
        const ImVec2 at{view.pos.x + (clip.x / clip.w * 0.5f + 0.5f) * view.size.x, view.pos.y + (0.5f - clip.y / clip.w * 0.5f) * view.size.y};
        const float reach = 12.0f * focal / clip.w;
        const float dx = mouse.x - at.x, dy = mouse.y - at.y;
        const float share = std::sqrt(dx * dx + dy * dy) / (std::max)(reach, 4.0f);
        if (share < best_share) {
            best_share = share;
            best = car;
        }
    }
    return best;
}

// The mouse's ray (input.ObjectUnderCursor): from the camera through the
// mouse by the camera's axes and its vertical field of view; the scene's
// axes are the route's (scene_point), right = up x forward there.
std::optional<std::pair<mods::Point, mods::Point>> ModUi::cursor_ray() const {
    auto& i = *impl_;
    if (!i.camera) return std::nullopt;
    const auto view = ui::game_view();
    const auto mouse = ImGui::GetIO().MousePos;
    if (view.size.x < 2.0f || view.size.y < 2.0f || mouse.x < view.pos.x || mouse.y < view.pos.y || mouse.x > view.pos.x + view.size.x ||
        mouse.y > view.pos.y + view.size.y)
        return std::nullopt;
    const auto& c = *i.camera;
    const double nx = (mouse.x - view.pos.x) / view.size.x * 2.0 - 1.0;
    const double ny = 1.0 - (mouse.y - view.pos.y) / view.size.y * 2.0;
    const double half = std::tan(c.fov * 0.5 * 3.14159265358979 / 180.0);
    const double aspect = static_cast<double>(view.size.x) / view.size.y;
    const auto& f = c.forward;
    const auto& u = c.up;
    mods::Point r{u.y * f.z - u.z * f.y, u.z * f.x - u.x * f.z, u.x * f.y - u.y * f.x};
    const double rl = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z);
    if (rl < 1e-9) return std::nullopt;
    r = {r.x / rl, r.y / rl, r.z / rl};
    mods::Point d{f.x + (r.x * nx * aspect + u.x * ny) * half, f.y + (r.y * nx * aspect + u.y * ny) * half,
                  f.z + (r.z * nx * aspect + u.z * ny) * half};
    const double dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (dl < 1e-9) return std::nullopt;
    return std::pair{c.position, mods::Point{d.x / dl, d.y / dl, d.z / dl}};
}

void ModUi::line(const mods::Point& from, const mods::Point& to, const std::uint32_t rgba, const double seconds) {
    auto& i = *impl_;
    if (i.shapes.size() >= debug_most) i.shapes.erase(i.shapes.begin(), i.shapes.begin() + static_cast<std::ptrdiff_t>(debug_most / 8));
    i.shapes.push_back({.a = from, .b = to, .rgba = rgba, .until = seconds > 0.0 ? ImGui::GetTime() + seconds : 0.0});
}

void ModUi::text(const mods::Point& at, const std::string& text, const std::uint32_t rgba, const double seconds) {
    auto& i = *impl_;
    if (i.shapes.size() >= debug_most) i.shapes.erase(i.shapes.begin(), i.shapes.begin() + static_cast<std::ptrdiff_t>(debug_most / 8));
    i.shapes.push_back({.label = true, .a = at, .text = text, .rgba = rgba, .until = seconds > 0.0 ? ImGui::GetTime() + seconds : 0.0});
}

std::optional<mods::CameraData> ModUi::camera() const {
    return impl_->camera;
}

#else // without RmlUi or ImGui: the mods' documents refused, the rest silent

struct ModUi::Impl {
    std::vector<std::pair<net::v2::MessageType, net::Bytes>> form_out;
    std::optional<mods::CameraData> camera;
};

ModUi::ModUi() : impl_(std::make_unique<Impl>()) {}
ModUi::~ModUi() = default;
void ModUi::begin_frame(Frame) {}
void ModUi::set_camera(const std::optional<mods::CameraData>& camera, const glm::mat4&, const mods::Point&) { impl_->camera = camera; }
void ModUi::set_form_files(std::function<std::shared_ptr<const core::Vfs>(const std::string&)>) {}
void ModUi::draw() {}
void ModUi::form_open(const net::v2::FormOpen& form) {
    impl_->form_out.emplace_back(net::v2::MessageType::form_closed, net::v2::encode(net::v2::FormClosed{.form = form.form}));
}
void ModUi::form_model(const net::v2::FormModel&) {}
void ModUi::form_close(std::uint64_t) {}
std::vector<std::pair<net::v2::MessageType, net::Bytes>> ModUi::take_form_messages() { return std::exchange(impl_->form_out, {}); }
void ModUi::forms_gone() {}
std::vector<ModUi::KeyInfo> ModUi::keys() const { return {}; }
void ModUi::set_own_key(const std::string&, const std::string&) {}
void ModUi::draw_keys() {}
std::size_t ModUi::documents() const noexcept { return 0; }
std::uint64_t ModUi::open(const mods::DocumentSpec&, std::string& error) {
    error = tr("this openRTS is built without RmlUi");
    return 0;
}
std::uint64_t ModUi::open_screen(const mods::ScreenSpec&, std::string& error) {
    error = tr("this openRTS is built without RmlUi");
    return 0;
}
void ModUi::set_model(std::uint64_t, const std::string&, const core::json5::Value&) {}
void ModUi::set_visible(std::uint64_t, bool) {}
void ModUi::close(std::uint64_t) {}
std::optional<std::string> ModUi::element(std::uint64_t, const std::string&) { return std::nullopt; }
bool ModUi::set_element(std::uint64_t, const std::string&, const std::string&, const std::string&, const std::string&) { return false; }
std::vector<mods::UiEvent> ModUi::take_events() { return {}; }
std::vector<std::uint64_t> ModUi::take_closed() { return {}; }
void ModUi::message(const std::string& text, const std::string&) { std::cout << text << std::endl; }
std::uint64_t ModUi::play(const mods::SoundSpec&, std::string& error) {
    error = tr("the game's sound is off");
    return 0;
}
bool ModUi::playing(std::uint64_t) const { return false; }
void ModUi::set_volume(std::uint64_t, double) {}
void ModUi::stop(std::uint64_t) {}
void ModUi::bind(const std::string&, const std::string&, const std::string&) {}
void ModUi::unbind(const std::string&) {}
std::string ModUi::key_of(const std::string&) const { return {}; }
std::vector<std::string> ModUi::take_pressed() { return {}; }
std::optional<std::uint64_t> ModUi::car_under_cursor() const { return std::nullopt; }
std::optional<std::pair<mods::Point, mods::Point>> ModUi::cursor_ray() const { return std::nullopt; }
void ModUi::line(const mods::Point&, const mods::Point&, std::uint32_t, double) {}
void ModUi::text(const mods::Point&, const std::string&, std::uint32_t, double) {}
std::optional<mods::CameraData> ModUi::camera() const { return impl_->camera; }

#endif

} // namespace openrts::viewer
