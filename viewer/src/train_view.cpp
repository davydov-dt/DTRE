#ifdef OPENRTS_HAS_WGPU
#include "train_view.hpp"
#include "cargo_system.hpp"
#include <openrts/core/file_time.hpp>
#include <openrts/core/guarded_job.hpp>
#include <openrts/core/installation.hpp>

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/model_loader.hpp>
#include "cargo_view.hpp"
#include "train_displays.hpp"

#include <openrts/core/core.hpp>
#include <openrts/tape/journal.hpp>
#include <bit>
#include <openrts/net/placement.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/profile.hpp>

#include <openrts/renderer/car_box_shape.hpp>
#include <openrts/renderer/photometric.hpp>
#include <openrts/renderer/route_space.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <functional>
#include <future>
#include <iomanip>
#include <set>
#include <sstream>
#include <iostream>
#include <tuple>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>

#include <fstream>
#include <iterator>
#include <random>

#include <openrts/formats/shape_animation.hpp>
#include <openrts/formats/shape_file.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/simulation/joint_items.hpp>
#include <openrts/simulation/auto_mode.hpp>
#include <openrts/simulation/distributor.hpp>
#include <openrts/simulation/klub.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/simulation/train_lights.hpp>
#include <openrts/simulation/track_profile.hpp>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/trackmap/track_map.hpp>
#include <openrts/ui/game_view.hpp>
#endif

#include "key_layout.hpp"
#include "mod_files.hpp"
#include "rts_config.hpp"
#include "ui_fonts.hpp"
#include "ui_text.hpp"
#include "brake_settings_ui.hpp"
#include "profile_strip.hpp"
#include "drive_panel.hpp"
#include "hud_style.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {
namespace {

// The Train window's passenger cars' draft gear (BrakeSettings::passenger_gear).
[[nodiscard]] formats::DraftGear passenger_draft_gear(const int choice) noexcept {
    return choice == 1 ? formats::DraftGear::r2p : choice == 2 ? formats::DraftGear::r5p : formats::DraftGear::file;
}

// OPENRTS_SOUND_TRACE set: the player's cab sound logs what its streams do.
bool sound_trace() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        const bool set = _dupenv_s(&value, &size, "OPENRTS_SOUND_TRACE") == 0 && value != nullptr;
        std::free(value);
        return set;
#else
        return std::getenv("OPENRTS_SOUND_TRACE") != nullptr;
#endif
    }();
    return on;
}

// OPENRTS_DOOR_PICK set: the cab's doors under the mouse, aimed at
// each from the eye, logged closed and again open.
bool door_pick_test() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        const bool set = _dupenv_s(&value, &size, "OPENRTS_DOOR_PICK") == 0 && value != nullptr;
        std::free(value);
        return set;
#else
        return std::getenv("OPENRTS_DOOR_PICK") != nullptr;
#endif
    }();
    return on;
}

// OPENRTS_PLACEMENT_CHECK set: once the driven train stands, its cars but
// the second picked and saved as a placement, shown where they stand, and
// how far each shown car is from the one it came from, logged.
bool placement_check() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        const bool set = _dupenv_s(&value, &size, "OPENRTS_PLACEMENT_CHECK") == 0 && value != nullptr;
        std::free(value);
        return set;
#else
        return std::getenv("OPENRTS_PLACEMENT_CHECK") != nullptr;
#endif
    }();
    return on;
}

constexpr float pi = 3.14159265358979f;
// Rail head above the track centre line (the TDB height): the top of the
// standard MSTS rail profile (GLOBAL/SHAPES/A1t10mStrt.s: 0.325 m).
constexpr float rail_top = 0.325f;
// Lift of a car whose shape has no WHEELS nodes: a shape origin at the tread.
constexpr float default_lift = 0.3f;
constexpr std::uint64_t placement_owner = 0;

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

[[nodiscard]] const char* handle_name(const simulation::DriverHandles::BrakeHandle handle) {
    switch (handle) {
    case simulation::DriverHandles::BrakeHandle::charge:
        return tr("I charge");
    case simulation::DriverHandles::BrakeHandle::running:
        return tr("II running");
    case simulation::DriverHandles::BrakeHandle::lap:
        return tr("III lap");
    case simulation::DriverHandles::BrakeHandle::lap_feed:
        return tr("IV lap+feed");
    case simulation::DriverHandles::BrakeHandle::ep_service:
        return tr("VE EP service");
    case simulation::DriverHandles::BrakeHandle::service:
        return tr("V service");
    case simulation::DriverHandles::BrakeHandle::emergency:
        return tr("VI emergency");
    }
    return "?";
}

[[nodiscard]] float wrap_angle(float angle) {
    while (angle > pi) angle -= 2.0f * pi;
    while (angle < -pi) angle += 2.0f * pi;
    return angle;
}

[[nodiscard]] float mix_angle(const float from, const float to, const float t) {
    return from + wrap_angle(to - from) * t;
}

// The signal ahead as the driver's hints name it (the F4 card, the limits
// panel, a display's SignalColour): by the lights its obeyed head shows as
// the signal is drawn (simulation::head_lights). Until 2026-12-21 the
// aspect's class named the colour, and an entry signal's CLEAR_2 drawn as a
// flashing yellow was "green" (testers 2026-12-19). STOP, STOP_AND_PROCEED
// and RESTRICTING keep the names of what they mean, with their lights'
// dots; the class alone names and colours a head that shows no light (an
// invisible marker's "No Light").
struct SignalLooks {
    std::string name;
    struct Dot {
        std::uint32_t colour{};
        bool on = true; // a flashing light in its dark half
    };
    std::vector<Dot> dots;
    std::string colour; // a display's SignalColour: red, yellow, green, white, blue or empty
};

[[nodiscard]] std::uint32_t dot_colour(const simulation::LightColour colour) {
    using C = simulation::LightColour;
    switch (colour) {
    case C::red: return IM_COL32(230, 50, 40, 255);
    case C::yellow: return IM_COL32(250, 210, 40, 255);
    case C::green: return IM_COL32(60, 210, 90, 255);
    case C::white: return IM_COL32(240, 240, 240, 255);
    case C::blue: return IM_COL32(70, 120, 250, 255);
    case C::other: break;
    }
    return IM_COL32(120, 120, 120, 255);
}

[[nodiscard]] SignalLooks signal_looks(const simulation::SignalSystem* signals, const simulation::SignalAhead& next) {
    using A = formats::SignalAspect;
    using C = simulation::LightColour;
    SignalLooks out;
    const auto aspect = next.aspect;
    const char* meaning = aspect == A::stop               ? tr("stop signal")
                          : aspect == A::stop_and_proceed ? tr("stop, pass allowed")
                          : aspect == A::restricting      ? tr("call-on signal")
                                                          : nullptr;
    const simulation::SignalHead* head = signals && next.head < signals->heads().size() ? &signals->heads()[next.head] : nullptr;
    const auto lights = head ? simulation::head_lights(*head, signals->config()) : std::vector<simulation::LitLight>{};
    if (lights.empty()) {
        out.name = meaning                    ? meaning
                   : aspect <= A::approach_3 ? tr("yellow")
                   : aspect <= A::clear_2    ? tr("green")
                                             : tr("aspect unknown");
        out.colour = aspect == A::stop || aspect == A::stop_and_proceed ? "red"
                     : aspect == A::restricting                         ? "white"
                     : aspect <= A::approach_3                          ? "yellow"
                     : aspect <= A::clear_2                             ? "green"
                                                                        : "";
        out.dots.push_back({.colour = aspect == A::stop || aspect == A::stop_and_proceed ? IM_COL32(230, 50, 40, 255)
                                      : aspect == A::restricting                         ? IM_COL32(240, 240, 240, 255)
                                      : aspect <= A::approach_3                          ? IM_COL32(250, 210, 40, 255)
                                      : aspect <= A::clear_2                             ? IM_COL32(60, 210, 90, 255)
                                                                                         : IM_COL32(120, 120, 120, 255)});
        return out;
    }
    // A flashing light is on while the head's flash timer is in its lit part
    // (as SignalView draws it).
    const bool flash_lit = !head->type || head->flash_timer < head->type->flash_on;
    for (const auto& light : lights) out.dots.push_back({.colour = dot_colour(light.colour), .on = !light.flashing || flash_lit});
    const auto key = [](const C colour) -> const char* {
        switch (colour) {
        case C::red: return "red";
        case C::yellow: return "yellow";
        case C::green: return "green";
        case C::white: return "white";
        case C::blue: return "blue";
        case C::other: break;
        }
        return "";
    };
    out.colour = meaning ? (aspect == A::restricting ? "white" : "red") : key(lights.front().colour);
    if (meaning) {
        out.name = meaning;
        return out;
    }
    const auto word = [](const C colour) -> const char* {
        switch (colour) {
        case C::red: return tr("red");
        case C::yellow: return tr("yellow");
        case C::green: return tr("green");
        case C::white: return tr("white");
        case C::blue: return tr("blue");
        case C::other: break;
        }
        return tr("of another colour");
    };
    const auto two = [](const C colour) -> const char* {
        switch (colour) {
        case C::red: return tr("two red");
        case C::yellow: return tr("two yellow");
        case C::green: return tr("two green");
        case C::white: return tr("two white");
        case C::blue: return tr("two blue");
        case C::other: break;
        }
        return nullptr;
    };
    // Top first; two alike lit the same way are "two yellow".
    std::vector<std::string> parts;
    for (std::size_t k = 0; k < lights.size();) {
        const auto& light = lights[k];
        const char* pair = k + 1 < lights.size() && lights[k + 1].colour == light.colour && lights[k + 1].flashing == light.flashing
                               ? two(light.colour)
                               : nullptr;
        if (pair) {
            parts.push_back(light.flashing ? trf("%s, flashing", pair) : std::string(pair));
            k += 2;
        } else {
            parts.push_back(light.flashing ? trf("%s flashing", word(light.colour)) : std::string(word(light.colour)));
            ++k;
        }
    }
    for (std::size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out.name += k + 1 == parts.size() ? tr(" and ") : ", ";
        out.name += parts[k];
    }
    return out;
}

// A car end's multiple-unit cables in its shape with no WagonObject for them
// (docs/animation.md; testers 2026-12-22: the 2ВЛ60К's EPTA / EPTOA, the
// cables between its sections and their caps): the keyed nodes nothing else
// moves under the parent node of an end's hoses and cocks (the 2ВЛ60К's
// RYKA, end A's: its BrakePipeA, ChargingPipeA, EndValveA nodes), on a car
// with SMECable at that end. They show the end's SME cables as an
// SMECableA / B would: frame 0 apart, the last joined. RTS leaves them at
// frame 0, the caps at every end; joined between the sections, the
// cables show there (the developer, 2026-12-22).
template <class Car, class LastFrame>
void add_end_cables(Car& car, const assets::Model& rig, const LastFrame& node_last_frame, const formats::ExteriorDetails& details) {
    using Kind = typename Car::StatePart::Kind;
    if (!car.definition || rig.animations.empty()) return;
    const auto parent_of = [&](const std::size_t m) { return m < rig.parents.size() ? rig.parents[m] : -1; };
    const auto find_node = [&](const std::string& name) -> std::int32_t {
        for (std::size_t m = 0; m < rig.nodes.size(); ++m)
            if (lower(rig.nodes[m].name) == lower(name)) return static_cast<std::int32_t>(m);
        return -1;
    };
    // An end's group: a node below the root holding an end's state objects,
    // of that end only (-1: of both).
    std::vector<std::pair<std::int32_t, int>> groups;
    for (const auto& part : car.state_parts) {
        if (part.shape || !part.object || part.kind == Kind::handbrake) continue;
        for (const auto& name : part.object->nodes) {
            const auto m = find_node(name);
            if (m < 0) continue;
            const auto p = parent_of(static_cast<std::size_t>(m));
            if (p < 0 || parent_of(static_cast<std::size_t>(p)) < 0) continue;
            const int end = part.shape_front ? 0 : 1;
            const auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == p; });
            if (it == groups.end()) groups.emplace_back(p, end);
            else if (it->second != end) it->second = -1;
        }
    }
    const auto driven = [&](const std::int32_t m) {
        const auto has = [m](const auto& list, const auto& node_of) {
            return std::any_of(list.begin(), list.end(), [&](const auto& item) { return node_of(item) == m; });
        };
        const auto self = [](const std::int32_t n) { return n; };
        const auto first = [](const auto& pair) { return pair.first; };
        if (has(car.wheels, self) || has(car.bogies, first) || has(car.pantograph_nodes, first) || has(car.chock_nodes, first)) return true;
        if (has(car.door_nodes, [](const auto& d) { return d.node; })) return true;
        return std::any_of(car.state_parts.begin(), car.state_parts.end(), [&](const auto& part) {
            return !part.shape && std::find(part.nodes.begin(), part.nodes.end(), m) != part.nodes.end();
        });
    };
    const auto keyed = [&](const std::int32_t m) {
        for (const auto& node : rig.animations.front().nodes)
            if (node.matrix_index == m && (!node.positions.empty() || !node.rotations.empty())) return true;
        return false;
    };
    std::vector<typename Car::StatePart> added;
    std::vector<formats::WagonObject> objects;
    for (const auto& [group, end] : groups) {
        if (end < 0 || car.definition->cable_ends(false)[static_cast<std::size_t>(end)] == 0) continue;
        formats::WagonObject object{.kind = end == 0 ? "smecablea" : "smecableb", .num_states = 2};
        typename Car::StatePart part{.kind = Kind::sme_cable, .shape_front = end == 0};
        for (std::size_t c = 0; c < rig.nodes.size(); ++c) {
            const auto node = static_cast<std::int32_t>(c);
            if (parent_of(c) != group || !keyed(node) || driven(node)) continue;
            object.nodes.push_back(rig.nodes[c].name);
            for (std::size_t d = 0; d < rig.nodes.size(); ++d) {
                // c and the nodes under it
                for (auto at = static_cast<std::int32_t>(d); at >= 0; at = parent_of(static_cast<std::size_t>(at))) {
                    if (at != node) continue;
                    part.nodes.push_back(static_cast<std::int32_t>(d));
                    part.last_frame = (std::max)(part.last_frame, node_last_frame(d));
                    break;
                }
            }
        }
        if (part.nodes.empty()) continue;
        part.found = true;
        objects.push_back(std::move(object));
        added.push_back(std::move(part));
    }
    if (added.empty()) return;
    // Kept with the .sd's own (what the state parts point into).
    auto merged = std::make_shared<formats::ExteriorDetails>(car.details ? *car.details : details);
    const auto* before = car.details ? car.details->wagon_objects.data() : nullptr;
    const auto own = merged->wagon_objects.size();
    merged->wagon_objects.insert(merged->wagon_objects.end(), objects.begin(), objects.end());
    for (auto& part : car.state_parts)
        if (part.object && before) part.object = &merged->wagon_objects[static_cast<std::size_t>(part.object - before)];
    for (std::size_t k = 0; k < added.size(); ++k) {
        added[k].object = &merged->wagon_objects[own + k];
        car.state_parts.push_back(std::move(added[k]));
    }
    car.details = std::move(merged);
}

// A car's WagonObjects shown by their state (TrainView::Car::state_parts,
// docs/animation.md), stepped to the frame of the state each shows now.
// The state is the flag as the car keeps it (ts.h Wagon flags, RTS
// 0x10000.. for the cables): a hose or the EP line 1 disconnected, an end
// cock 1 closed, a cable 1 connected; the handbrake 1 on, the coupler lock
// 1 held open. Checked on the cars of the test install (2026-12-21): with
// StateKeyFrames ( 1 0 ) state 1 gives frame 0, where the 2ВЛ60К's CLOS_TMA,
// the 750 mm cars' and the ED9M's TM_CLOSE hang at the end and the joined
// OPEN / TM_OPEN hose is away; and the tail discs (BrakePipeA ( Shape (
// DISK.s ) FirstStateInvisible ( 1 ) ), 400 cars) show in state 1 only, at
// a train's free end. A is the shape's front: the flags go by the train's
// front, so a turned car's A is the train's rear end of it.
template <class Car>
void step_state_parts(Car& car, const simulation::CarState& state) {
    if (car.state_parts.empty()) return;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const double since = car.state_parts_at > 0.0 ? now - car.state_parts_at : 1e9;
    car.state_parts_at = now;
    using Kind = typename Car::StatePart::Kind;
    for (auto& part : car.state_parts) {
        const bool front = part.shape_front != car.flipped;
        const auto bit = [&](const std::uint8_t flags, const std::uint8_t at_front, const std::uint8_t at_rear) {
            return (flags & (front ? at_front : at_rear)) != 0 ? 1u : 0u;
        };
        std::uint32_t value = 0;
        switch (part.kind) {
        case Kind::brake_pipe: value = bit(state.pipe_ends, simulation::pipe_hose_front, simulation::pipe_hose_rear); break;
        case Kind::charging_pipe: value = bit(state.pipe_ends, simulation::charging_hose_front, simulation::charging_hose_rear); break;
        case Kind::end_valve: value = bit(state.pipe_ends, simulation::pipe_cock_front, simulation::pipe_cock_rear); break;
        case Kind::ep_cable: value = bit(state.pipe_ends, simulation::ep_cable_front, simulation::ep_cable_rear); break;
        case Kind::sme_cable: value = bit(state.cables, simulation::cable_sme_front, simulation::cable_sme_rear); break;
        case Kind::hv_cable: value = bit(state.cables, simulation::cable_hv_front, simulation::cable_hv_rear); break;
        case Kind::handbrake: value = state.handbrake > 0.01f ? 1u : 0u; break;
        case Kind::coupling_lock: value = bit(state.coupler_open, simulation::coupler_open_front, simulation::coupler_open_rear); break;
        }
        const auto target = part.object ? part.object->state_frame(value, part.last_frame) : std::optional<float>{};
        // Shown or hidden at once; from one state's frame to the other's
        // over AnimTime.
        if (!target || !part.frame || part.object->anim_time <= 0.001f || since > 1.0) {
            part.frame = target;
            continue;
        }
        float low = 0.0f, high = part.last_frame;
        if (!part.object->state_key_frames.empty()) {
            low = 1e9f;
            high = -1e9f;
            for (const float key : part.object->state_key_frames) {
                if (key < 0.0f) continue;
                low = (std::min)(low, key);
                high = (std::max)(high, key);
            }
        }
        const float rate = (std::max)(high - low, 0.01f) / part.object->anim_time;
        const float step = rate * static_cast<float>(since);
        const float delta = *target - *part.frame;
        part.frame = std::abs(delta) <= step ? *target : *part.frame + (delta > 0.0f ? step : -step);
    }
}

[[nodiscard]] bool any_handle(const SceneInput& input) {
    return input.throttle_up || input.throttle_down || input.reverser_forward || input.reverser_back || input.brake_more
        || input.brake_less || input.independent_more || input.independent_less || input.toggle_ep;
}

// Whether a click goes to the screen's object under the mouse rather than to
// the control: a switch before the screen wins (a display's own node is the
// screen itself), and so does one under an object the click would not change
// (a lit overlay over a keypad: the ЭП20's БЛОК, testers 2026-12-08).
[[nodiscard]] bool screen_takes_click(const CabScreens::Picked& screen, const std::optional<CabView::Picked>& control) {
    return !control || !control->control || (screen.works && screen.distance < control->distance + 0.005f);
}

} // namespace

struct TrainView::Car {
    const formats::WagonDefinition* definition = nullptr;
    std::uint32_t key{}; // this car in the game: follows it through couplings (the .con UiD repeats)
    core::VirtualPath shape;
    std::string folder;
    std::string file;    // its .eng / .wag stem in the folder (situations)
    bool engine = false; // an .eng
    bool flipped = false;
    // Its files are not here: a stand-in (formats::stand_in_wagon) drawn as
    // a dark box (renderer car_box_shape.hpp), a network game's train.
    bool stand_in = false;
    bool requested = false; // its shape asked for (TrainView::shape_loads_)
    bool fitted = false;
    bool script_tried = false;
    float lift = default_lift;
    std::vector<std::int32_t> wheels;
    // The wheels' and bogies' rest matrices in the shape (their chain from
    // the root), to keep them on the rails while the body moves on its
    // springs; a wheel under a bogie follows its bogie (not loose).
    std::vector<glm::mat4> wheel_rest;
    std::vector<bool> wheel_loose;
    // How far each wheel set has spun beyond the run while its axle slipped
    // (боксование, CarState::wheelslip), rad: the k-th "wheels" node is axle
    // k, as RTS numbers them (0x4F0BC8).
    std::vector<float> wheel_spin;
    std::vector<glm::mat4> bogie_rest; // by bogies
    // Pantograph nodes (PANTOGRAPH*<n>): node, pantograph number 1..8; the
    // number's z along the shape (to tell the rear one).
    std::vector<std::pair<std::int32_t, std::uint8_t>> pantograph_nodes;
    std::array<float, simulation::pantograph_count> pantograph_z{};
    std::uint32_t pantograph_frames{};    // frames of the shape's animation
    // Its arcs: bit n-1, pantograph n's head rises to the wire (not a roof
    // switch on its channel); each one's head along the shape when up.
    std::uint8_t pantograph_wire = 0xFF;
    std::array<float, simulation::pantograph_count> pantograph_head_z{};
    // The pantographs' state is the car's (simulation::CarPantographs,
    // pantographs_of()): wanted up, risen, heard, sent.
    // The shape's ExteriorDoors as drawn: door k of the car's doors
    // (simulation::CarDoors, doors_of(): their state is the car's, kept by
    // its CarId) is node door_nodes[k] of the shape. The passenger doors open
    // by the DLL's door states (GM_DOOR_OPEN by GlobalID), the cab doors as
    // the cab's doors.
    struct DoorNode {
        std::int32_t node = -1;
        float last_frame{}; // the node's own last key frame (the shape's animation is longer)
    };
    std::vector<DoorNode> door_nodes;
    // Its shape .sd's ESD_Exterior_Details when the engineer can walk on it
    // or climb it (ExteriorPlanes, ExteriorLadders, ExteriorLedges: RTS mode 6).
    std::shared_ptr<const formats::ExteriorDetails> outside;
    bool cold = false;      // an engine started cold (the consist's Cold; RTS LocoFlags bit 3)
    // Its lights' state is the car's (simulation::CarLights, lights_of()).
    // A remote car's Var1..Var8 as its owner sends them (0x463D): its
    // sounds' (sounds_of).
    // Its owner's whole sound state (0x463A) until its sound object is made.
    std::vector<std::uint32_t> remote_sound_restore;
    // The streams of the owner's last whole view (openrts_car_view).
    std::vector<std::uint16_t> view_streams;
    // The driven train's sound for the network (take_driven_sound).
    std::vector<std::uint32_t> net_triggers;
    std::array<float, 8> net_vars{};
    float net_travelled{};
    // FreightAnim of its consist entry: objects fastened to the car and the cargo.
    std::vector<formats::ConsistFreight> freight;
    std::vector<core::VirtualPath> freight_shapes; // resolved, empty when missing
    // Its .wag's own FreightAnim (its cargo, details, a shadow), drawn where
    // the car's shape is: its place in freight_shapes, past the consist's.
    std::optional<std::size_t> wag_freight;
    bool freight_requested = false; // its FreightAnim shapes asked for (TrainView::freight_loads_)
    // Cargo loaded at pickups (cargo_view.hpp): its loading (RTSCargo.dat's
    // WagonType), its mass without it, the models its loads were drawn with.
    std::optional<simulation::CarCargo> cargo;
    float base_mass{};
    mutable std::vector<core::VirtualPath> cargo_paths;
    // A scenario's car: the service and train it started in (its ID with its uid).
    std::optional<std::pair<std::uint32_t, std::uint32_t>> activity_origin;
    // The scenario's sounds on it (StaticObjects SOUND): SendSoundTrigger's codes.
    struct ActivitySound {
        std::int32_t object{};
        core::VirtualPath path;
        std::shared_ptr<formats::SoundScript> script;
        std::unique_ptr<audio::SoundInstance> instance;
        std::vector<std::uint32_t> pending;
        bool tried = false;
    };
    std::vector<ActivitySound> activity_sounds;
    std::vector<std::pair<std::int32_t, bool>> bogies; // matrix, is front bogie (in the shape)
    // The wheel chocks drawn on the car's shape (.sd WagonObjects DragA /
    // DragB with FirstStateInvisible: the BASH nodes of the MaDaDev cars):
    // a node (and those under it) and whether it is at the shape's front
    // end (its z), shown only while a chock is at that end.
    std::vector<std::pair<std::int32_t, bool>> chock_nodes;
    // Or chocks of their own shape (most cars: DragA ( Shape ( DRAG.s 0 )
    // Position .. Direction .. )): its path in freight_shapes (loaded and let
    // go with them), where it stands in the car's shape, the end it is at.
    struct ChockShape {
        std::size_t shape{}; // in freight_shapes
        glm::mat4 placement{1.0f};
        bool shape_front = true;
    };
    std::vector<ChockShape> chock_shapes;
    // Its other WagonObjects shown by their state (docs/animation.md): the
    // hoses, end cocks, cables, the handbrake, the coupler lock. Their
    // ChildNodes with the nodes under them take the frame of the state
    // (formats::WagonObject::state_frame), moving there over AnimTime; or a
    // shape of their own (a tail disc, DISK.s) drawn while the state shows
    // it (testers 2026-12-19: a lone 2ВЛ60К had its hoses joined).
    struct StatePart {
        enum class Kind : std::uint8_t { brake_pipe, charging_pipe, end_valve, ep_cable, sme_cable, hv_cable, handbrake, coupling_lock };
        Kind kind{};
        bool shape_front = true; // A: the shape's front end; B its rear
        const formats::WagonObject* object = nullptr; // in `details`
        std::vector<std::int32_t> nodes; // in the car's shape, or its own
        float last_frame{};
        std::optional<std::size_t> shape; // its own, in freight_shapes
        glm::mat4 placement{1.0f};
        bool found = false; // its own shape's nodes looked up
        std::optional<float> frame; // now (none: not drawn)
    };
    std::shared_ptr<const formats::ExteriorDetails> details; // what the state parts point into
    std::vector<StatePart> state_parts;
    double state_parts_at{}; // steady clock, s: their last step
    // ESD_Interior_Parts with their children: not drawn while its outside
    // is seen from its cab.
    std::vector<std::int32_t> interior_part_nodes;
    // Its nodes with key frames that nothing here moves (not wheels, bogies,
    // pantographs, doors, chocks or state parts), whose rest matrix is not
    // their frame 0: drawn at frame 0, as RTS draws them (testers
    // 2026-12-22: the 2ВЛ60К's EPTA / EPTOA, the cables between its sections
    // and their caps, keyed in and out at frames 0 and 1 by no WagonObject:
    // RTS shows the caps, the shape's rest pose the cables at every end).
    std::vector<std::int32_t> still_nodes;
    std::shared_ptr<const formats::SoundScript> script;
    core::VirtualPath script_path;
    std::unique_ptr<audio::SoundInstance> sound;
    std::optional<formats::SoundOwner> sound_owner; // what `sound` was built for (none: no group for it)
    bool sound_traffic = false;                      // built for the server's TRAFFIC train (a remote one)
    std::uint32_t uid{};    // UiD of its consist entry
    std::uint32_t number{}; // RTS car number (car +16): train << 18 | record << 10 | UiD, stays with the car
    // The cab sound (RTSCabinSound) of the engine the player drives.
    bool cab_script_tried = false;
    std::shared_ptr<const formats::SoundScript> cab_script;
    core::VirtualPath cab_script_path;
    std::unique_ptr<audio::SoundInstance> cab_sound;
    bool flat_told = false; // the player was told of its flat
    // The engine's AuxLibrarySound scripts (Brakes.sms, Usavp.sms, ...): a
    // sound object per library, played with that library's own triggers.
    struct AuxSound {
        std::size_t library{}; // in definition->engine->aux_libraries
        std::shared_ptr<const formats::SoundScript> script;
        core::VirtualPath path;
        std::unique_ptr<audio::SoundInstance> instance;
        // openRTS: its ЭПК's stream alone (Brakes.sms: the whistle, the
        // block's, the key), heard from the first or last car's view (F3)
        // too, where the cab's own sounds are silent (testers).
        std::shared_ptr<const formats::SoundScript> alert_script;
        std::unique_ptr<audio::SoundInstance> alerts;
        bool alerts_tried = false;
    };
    bool aux_sounds_tried = false;
    std::vector<AuxSound> aux_sounds;
};

// The simulation's train (simulation::TrainRun: the train, its role,
// traffic, the DLL host's place, ...) and what draws it.
struct TrainView::Unit : simulation::TrainRun {
    std::vector<Car> cars;
    // Another computer's train: its speed at the last step and the
    // acceleration eased from it (its bodies' sway, Train::sway_moved).
    float moved_speed = 0.0f, moved_acceleration = 0.0f;
    std::vector<simulation::CarPlacement> previous, current;
    std::vector<double> previous_travelled, current_travelled;
    // Each car's bogies' wheels turned (CarState::rolled: they stand in a
    // slide), at the same two steps.
    std::vector<std::array<double, 2>> previous_rolled, current_rolled;
    void take_rolled() {
        current_rolled.resize(train->cars().size());
        for (std::size_t i = 0; i < current_rolled.size(); ++i) current_rolled[i] = train->cars()[i].rolled;
    }
    // The bodies on their springs (CarState::body) at the last two steps:
    // drawn between them like the placements, not stepping at 20 Hz.
    std::vector<BodyOffset> previous_body, current_body;
    // A remote train as its owner sent it for his helpers (0x45E5): its
    // driven car, that car's УР and the couplers' forces for F5 (the air
    // and the cars' forces go into its cars' states).
    std::optional<ShownCars> shown;
    // A remote TRAFFIC train the server drives (no owner sends its sound):
    // heard as a traffic train here, its engines by the seeming throttle
    // worked out from its acceleration (set_remote_traffic).
    bool remote_traffic = false;
    float remote_throttle = 0.1f;
    bool remote_pulling = false;

    // Both interpolation ends at the train's present state.
    void settle() {
        check_ids();
        previous = current = train->placements();
        current_travelled.resize(train->cars().size());
        for (std::size_t i = 0; i < current_travelled.size(); ++i) current_travelled[i] = train->cars()[i].travelled;
        previous_travelled = current_travelled;
        take_rolled();
        previous_rolled = current_rolled;
        take_body();
        previous_body = current_body;
    }
    // Cars as entities, step 1: the view's cars and the simulation's are the
    // same cars in the same order (their keys the train's CarIds), after a
    // coupling, a cut, a train made. Told once if they part; nothing else
    // changes.
    void check_ids() const {
        const auto& sim = train->cars();
        bool same = sim.size() == cars.size();
        for (std::size_t i = 0; same && i < cars.size(); ++i) same = sim[i].id.value == cars[i].key;
        static bool told = false;
        if (!same && !told) {
            told = true;
            std::cerr << trf("cars: a train's cars and its simulation's CarIds are out of step (%zu / %zu cars)", cars.size(), sim.size())
                      << std::endl;
        }
    }
    void take_body() {
        current_body.resize(train->cars().size());
        for (std::size_t i = 0; i < current_body.size(); ++i) {
            const auto& car = train->cars()[i];
            current_body[i] = {glm::vec3{car.body[0], car.body[1], car.body[2]},
                               glm::vec3{car.body_turn[0], car.body_turn[1], car.body_turn[2]}};
        }
    }
};

TrainView::TrainView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const formats::RoutePosition origin,
                     simulation::TrackNetwork& network)
    : vfs_(std::move(vfs)), route_(std::move(route)), origin_(origin), network_(&network) {
    paths_ = formats::load_train_paths(*vfs_, route_);
    std::erase_if(paths_, [](const formats::TrainPath& path) { return !path.ok(); });
    load_user_paths();
    dispatcher_ = std::make_unique<simulation::Dispatcher>(network);
    const auto definition = formats::load_route_definition(*vfs_, route_);
    limits_ = std::make_unique<simulation::SpeedLimits>(network, definition.ok() ? definition.speed_limit : 0.0f);
    limits_without_tolerance_ = remembered("limits_without_tolerance").value_or("0") == "1";
    limits_->set_without_tolerance(limits_without_tolerance_);
    // The body sway kept between games (testers 2026-11-21: it came back
    // at 1.0 every time, the head's was kept).
    if (const auto sway = remembered("body_sway")) {
        char* end = nullptr;
        const float value = std::strtof(sway->c_str(), &end);
        if (end != sway->c_str() && value >= 0.0f && value <= 10.0f) sway_scale_ = value;
    }
    route_tolerance_ = definition.ok() ? definition.timetable_tolerance : 0.0f;
    electrification_ = simulation::Electrification::load(*vfs_, route_, network);
    if (!electrification_->data().error.empty()) std::cout << "electrification: " << electrification_->data().error << '\n';
    cargo_ = std::make_unique<CargoSystem>(vfs_, route_, origin_);
}

std::filesystem::path TrainView::user_path_folder() const {
    return user_data_directory() / "user_paths" / std::string(route_.filename());
}

void TrainView::load_user_paths() {
    std::error_code error;
    const auto folder = user_path_folder();
    if (!std::filesystem::is_directory(folder, error)) return;
    std::vector<formats::TrainPath> saved;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.path().extension() != ".pat") continue;
        std::ifstream input(entry.path(), std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(input)), {});
        auto path = formats::parse_train_path(bytes);
        if (!path.ok()) continue;
        const auto stem = entry.path().stem().u8string();
        path.file = "user/" + std::string(stem.begin(), stem.end());
        saved.push_back(std::move(path));
    }
    std::sort(saved.begin(), saved.end(), [](const auto& a, const auto& b) { return a.file < b.file; });
    std::erase_if(paths_, [](const formats::TrainPath& path) { return path.file.starts_with("user/"); });
    for (auto& path : saved) paths_.push_back(std::move(path));
}

TrainView::~TrainView() = default;

bool TrainView::loaded() const noexcept {
    return !units_.empty() && units_.front().train != nullptr;
}

bool TrainView::placed() const noexcept {
    return loaded() && units_.front().train->placed();
}

bool TrainView::activity_in_cab(const ActivityId train) const {
    return !units_.empty() && units_.front().role == Role::driven && units_.front().activity_id == train && engineer_.inside();
}

bool TrainView::activity_near(const ActivityId train, const formats::RoutePosition& at, const double radius,
                              const std::string_view reach) const {
    const auto unit = std::find_if(units_.begin(), units_.end(), [&](const Unit& u) { return u.activity_id == train; });
    if (unit == units_.end() || !unit->train) return false;
    // A car is in the radius when any of it is, coupler to coupler: the
    // scenarios put the point at a signal's place on the track (Pavlovsk's
    // exam: M20 at Radius 1), and a cab past it by its overhang has passed
    // it. Its bogies alone (placements) leave ~3 m at each end out.
    const auto ends = unit->train->car_ends();
    if (ends.empty()) return false;
    const glm::vec3 p = local(at);
    const glm::vec2 q{p.x, p.z};
    const auto within = [&](const simulation::CarPlacement& car) {
        // The car's line from its front to its rear, on the ground.
        const glm::vec3 a3 = local(car.front), b3 = local(car.rear);
        const glm::vec2 a{a3.x, a3.z}, b{b3.x, b3.z};
        const glm::vec2 ab = b - a;
        const float span = glm::dot(ab, ab);
        const float t = span > 1e-6f ? std::clamp(glm::dot(q - a, ab) / span, 0.0f, 1.0f) : 0.0f;
        return glm::length(q - (a + ab * t)) <= static_cast<float>(radius);
    };
    const auto mode = lower(std::string(reach));
    const auto& cars = ends;
    if (mode == "wagon_all") return std::all_of(cars.begin(), cars.end(), within);
    if (mode == "wagon_front") return within(cars.front());
    if (mode == "wagon_back") return within(cars.back());
    if (mode == "wagon_player" || mode == "player") {
        const std::size_t i = &*unit == &units_.front() && cab_car_ < cars.size() ? cab_car_ : 0;
        return within(cars[i]);
    }
    return std::any_of(cars.begin(), cars.end(), within);
}

std::optional<double> TrainView::activity_car_value(const ActivityId train, const std::int32_t number, const bool by_id,
                                                    const std::string_view area, const std::string_view name, const int idx,
                                                    const int sub) const {
    const Unit* unit = nullptr;
    std::size_t index = 0;
    if (by_id) {
        for (const auto& u : units_)
            for (std::size_t i = 0; i < u.cars.size() && !unit; ++i)
                if (u.cars[i].activity_origin == train && u.cars[i].uid == static_cast<std::uint32_t>(number)) {
                    unit = &u;
                    index = i;
                }
    } else {
        const auto found = std::find_if(units_.begin(), units_.end(), [&](const Unit& u) { return u.activity_id == train; });
        if (found != units_.end()) {
            unit = &*found;
            const auto count = static_cast<std::int32_t>(found->cars.size());
            const auto at = number >= 0 ? number : count + number;
            if (at < 0 || at >= count) return std::nullopt;
            index = static_cast<std::size_t>(at);
        }
    }
    if (!unit || index >= unit->train->cars().size() || index >= unit->cars.size()) return std::nullopt;
    const auto& state = unit->train->cars()[index];
    const auto key = lower(std::string(name));
    const auto signed_along = [&](const double value) { return idx == 0 ? std::abs(value) : idx == 1 ? value : -value; };
    if (key == "brakecylinder") return state.cylinder;
    if (key == "auxiliary") return state.auxiliary;
    if (key == "pipepressure") return sub == 1 || idx == 1 ? state.charging_pipe : state.pipe;
    if (key == "mainreservoir") return state.main_reservoir;
    if (key == "independentbrake") return state.independent;
    if (key == "handbrake") return state.handbrake * 100.0;
    if (key == "drag") {
        // The brake shoes (chocks): Idx 0 the bit mask (1 under the front
        // bogie, 2 the rear: the train's way, as PlaceDrag and the car menu
        // put them), 1 the front one, 2 the rear one.
        const auto mask = static_cast<std::uint32_t>(state.chocks & (simulation::chock_front | simulation::chock_rear));
        return idx == 1 ? static_cast<double>(mask & 1u) : idx == 2 ? static_cast<double>((mask >> 1) & 1u) : static_cast<double>(mask);
    }
    if (key == "velocity") return signed_along(state.velocity);
    if (key == "acceleration") return signed_along(state.acceleration);
    const auto where = lower(std::string(area));
    if (key == "smsstream") {
        const auto& car = unit->cars[index];
        const auto* sound = where == "cabin" ? car.cab_sound.get() : car.sound.get();
        return sound && sub >= 0 ? static_cast<double>(sound->stream_sounding(static_cast<std::size_t>(sub))) : 0.0;
    }
    const auto u = static_cast<std::size_t>(unit - units_.data());
    const auto* out = dll_car(u, index) ? dll_output(u, index) : nullptr;
    if (key == "panto") {
        // WAGON: the raised pantographs; CABIN: the ones the cab asks up
        // (the DLL's Engine Panto). Idx 0 the bit mask, 1..8 one of them.
        const std::uint32_t mask = where == "cabin" && out ? out->engine.panto : pantographs_of(unit->cars[index]).wanted;
        if (idx <= 0) return static_cast<double>(mask);
        return idx <= 8 ? static_cast<double>((mask >> (idx - 1)) & 1u) : 0.0;
    }
    if (key == "locostate") {
        // The locomotive's Engine, as its DLL set it: 0 the reverser,
        // 1 Power, 2 UR, 4 ALSNOn, 5 Wheelslip, 6 ThrottlePosition,
        // 7 MainSwitch (3, BatteryCharge, is not passed on by the host).
        if (!out || !out->has_engine) return std::nullopt;
        const auto& e = out->engine;
        switch (idx) {
        case 0: return static_cast<double>(e.reverse);
        case 1: return static_cast<double>(e.power);
        case 2: return static_cast<double>(e.equalising);
        case 4: return static_cast<double>(e.alsn_on);
        case 5: return static_cast<double>(e.wheelslip);
        case 6: return static_cast<double>(e.throttle);
        case 7: return static_cast<double>(e.main_switch);
        default: return std::nullopt;
        }
    }
    if (key == "switch") {
        // CABIN Switch Idx: SubIdx -1 its State, 0 its SetState, 1 its frame.
        if (where != "cabin" || !out || idx < 0 || static_cast<std::size_t>(idx) >= out->switches.size()) return std::nullopt;
        const auto& s = out->switches[static_cast<std::size_t>(idx)];
        return sub == 0 ? static_cast<double>(s.set_state) : sub == 1 ? static_cast<double>(s.current_frame) : static_cast<double>(s.state);
    }
    if (key == "playerinarea" || key == "playerinchair") {
        // activity_WagonStateVariables: -5 the player not in this car, -3 in
        // it but not in the object named (CABIN an engine's cab, SALON /
        // INTERIOR a passenger salon, WAGON its outside). PlayerInArea's
        // types: 2 the sound regions (InteriorArea), the others (-2
        // ExteriorPlane, 1 doors, 9, 10 Ledge) not told apart here; -2 in
        // another type, -1 in none. PlayerInChair's: 1 Chair (a cab's),
        // 2 Seat (a salon's); -4 not seated, -2 in the other type. Idx 0
        // (any type): type * 1000 + its index. The value: the index of the
        // area or seat of that type he is in; with a SubIdx, whether it is
        // that one (0 / 1).
        const bool here = !units_.empty() && unit == &units_.front() && index == engineer_car_
                          && (engineer_.inside() || engineer_.mode() == Engineer::Mode::on_car);
        if (!here) return -5.0;
        const auto* room = engineer_cab();
        const bool outside = engineer_.mode() == Engineer::Mode::on_car;
        const bool salon = room && room->salon();
        const bool object = where == "wagon" ? outside : !outside && room && (where == "cabin" ? !salon : salon);
        if (!object) return -3.0;
        const auto answer = [&](const int type, const std::optional<std::size_t> at, const double other) -> double {
            if (!at) return other;
            const double value = idx == 0 ? type * 1000.0 + static_cast<double>(*at) : static_cast<double>(*at);
            if (idx != 0 && idx != type) return -2.0;
            return sub >= 0 ? (value == static_cast<double>(sub) ? 1.0 : 0.0) : value;
        };
        if (key == "playerinchair") {
            if (outside || engineer_.mode() != Engineer::Mode::seated || engineer_.risen()) return -4.0;
            if (const auto seat = engineer_.seat()) return answer(2, seat, -4.0);
            return answer(1, engineer_.chair(), -4.0);
        }
        if (outside) return -1.0;
        // Seated: where the chair or seat puts him; on foot: his feet.
        glm::vec3 at = engineer_.feet();
        const auto& description = room->description();
        if (engineer_.mode() == Engineer::Mode::seated) {
            if (const auto seat = engineer_.seat(); seat && *seat < description.seats.size()) {
                const auto& p = description.seats[*seat].seated;
                at = {p[0], p[1], p[2]};
            } else if (engineer_.chair() < description.chairs.size()) {
                const auto& p = description.chairs[engineer_.chair()].seated;
                at = {p[0], p[1], p[2]};
            }
        }
        std::optional<std::size_t> in;
        for (std::size_t k = 0; k < description.areas.size() && !in; ++k) {
            const auto& a = description.areas[k];
            if (at.x >= (std::min)(a.x1, a.x2) && at.x <= (std::max)(a.x1, a.x2) && at.z >= (std::min)(a.z1, a.z2)
                && at.z <= (std::max)(a.z1, a.z2))
                in = k;
        }
        return answer(2, in, -1.0);
    }
    return std::nullopt;
}

std::size_t TrainView::activity_car_count(const ActivityId train) const {
    const auto unit = std::find_if(units_.begin(), units_.end(), [&](const Unit& u) { return u.activity_id == train; });
    return unit == units_.end() || !unit->train ? 0 : unit->train->cars().size();
}

void TrainView::activity_service_startup(const std::uint32_t service, const bool starts) {
    if (starts) {
        services_held_.erase(service);
    } else {
        services_held_.insert(service);
    }
}

void TrainView::activity_speed_limit(const ActivityId train, const float limit) {
    if (limit > 0.0f) {
        activity_speed_limits_[train] = limit;
    } else {
        activity_speed_limits_.erase(train);
    }
    std::cout << (limit > 0.0f ? trf("activity: train %u %u speed limit %d km/h", train.first, train.second,
                                     static_cast<int>(std::lround(limit * 3.6f)))
                               : trf("activity: train %u %u speed limit off", train.first, train.second))
              << std::endl;
    // Traffic keeps under it; off, its own maximum again.
    for (auto& unit : units_) {
        if (unit.activity_id != train || !unit.traffic) continue;
        auto& settings = unit.traffic->settings();
        const auto* service = activity_ ? activity_->service(train.first) : nullptr;
        const auto* own = service ? service->train(train.second) : nullptr;
        const float written = own ? own->max_speed.value_or(0.0f) : settings.max_speed;
        settings.max_speed = limit > 0.0f ? (written > 0.0f ? (std::min)(written, limit) : limit) : written;
        unit.traffic_settings = settings;
    }
}

simulation::SpeedLimit TrainView::limit_of(const Unit& unit) const {
    const bool rear_cab = !units_.empty() && &unit == &units_.front() && driven_from_rear();
    auto limit = limits_->evaluate(*unit.train, unit.speed_category(), 3000.0, rear_cab);
    if (unit.activity_id) {
        if (const auto own = activity_speed_limits_.find(*unit.activity_id); own != activity_speed_limits_.end()) {
            if (limit.current < 0.0f || own->second < limit.current) limit.current = own->second;
            if (limit.at_head < 0.0f || own->second < limit.at_head) limit.at_head = own->second;
            if (limit.ahead >= 0.0f && own->second < limit.ahead) limit.ahead = -1.0f; // no lower post ahead under it
        }
    }
    return limit;
}

std::optional<std::size_t> TrainView::activity_reverse_points(const ActivityId train) const {
    const auto unit = std::find_if(units_.begin(), units_.end(), [&](const Unit& u) { return u.activity_id == train; });
    if (unit == units_.end() || !unit->train) return std::nullopt;
    const auto* progress = dispatcher_->progress(unit->train->id());
    if (!progress) return std::nullopt;
    return progress->leg;
}

void TrainView::activity_sound_trigger(const std::int32_t object, const std::uint32_t code, const ActivityId train, const std::int32_t number) {
    for (auto& unit : units_) {
        if (object < 0) {
            if (unit.activity_id != train || unit.cars.empty()) continue;
            const auto count = static_cast<std::int32_t>(unit.cars.size());
            const auto at = std::clamp(number >= 0 ? number : count + number, 0, count - 1);
            sounds_of(unit.cars[static_cast<std::size_t>(at)]).triggers.push_back(code);
            sounds_of(unit.cars[static_cast<std::size_t>(at)]).cab_triggers.push_back(code);
            return;
        }
        for (auto& car : unit.cars)
            for (auto& sound : car.activity_sounds)
                if (sound.object == object) {
                    sound.pending.push_back(code);
                    return;
                }
    }
}

void TrainView::activity_modify_wagons(const ActivityId train, const formats::ActivityWagonGroup& group) {
    const auto unit = std::find_if(units_.begin(), units_.end(), [&](const Unit& u) { return u.activity_id == train; });
    if (unit != units_.end()) apply_wagon_group(*unit, group);
}

void TrainView::apply_wagon_group(Unit& unit, const formats::ActivityWagonGroup& group) {
    auto& train = *unit.train;
    const auto count = static_cast<std::int32_t>(train.cars().size());
    if (count == 0) return;
    const auto a = static_cast<std::size_t>(std::clamp(group.first, 0, count - 1));
    const auto b = static_cast<std::size_t>(group.last < 0 || group.last >= count ? count - 1 : group.last);
    using Flags = simulation::Train::CarFlags;
    // Only what is set: a flag touched wakes the train.
    const auto flags = [&](const std::size_t car, const Flags which, const std::uint8_t mask, const bool on) {
        if (mask != 0) train.set_car_flags(car, which, mask, on);
    };
    for (std::size_t i = a; i <= b; ++i) {
        if (group.handbrake) train.set_handbrake(i, *group.handbrake);
        if (group.cold && i < unit.cars.size() && unit.cars[i].engine) unit.cars[i].cold = *group.cold;
    }
    // The ends: pipe_ends' *_front bits (0x55) at the first car, *_rear
    // (0xAA) at the last (RTS: car flags & 0x55555500 / 0xAAAAAA00).
    flags(a, Flags::pipe_ends, group.ends_set & 0x55u, true);
    flags(a, Flags::pipe_ends, group.ends_clear & 0x55u, false);
    flags(b, Flags::pipe_ends, group.ends_set & 0xAAu, true);
    flags(b, Flags::pipe_ends, group.ends_clear & 0xAAu, false);
    flags(a, Flags::chocks, group.place_drag & simulation::chock_front, true);
    flags(b, Flags::chocks, group.place_drag & simulation::chock_rear, true);
}

void TrainView::retag_activity(const ActivityId from, const ActivityId to) {
    // Its SetSpeedLimit and SetDefaultUncouple go with it.
    if (const auto limit = activity_speed_limits_.find(from); limit != activity_speed_limits_.end() && from != to) {
        activity_speed_limits_[to] = limit->second;
        activity_speed_limits_.erase(from);
    }
    if (const auto rule = uncouple_rules_.find(from); rule != uncouple_rules_.end() && from != to) {
        uncouple_rules_[to] = rule->second;
        uncouple_rules_.erase(from);
    }
    for (auto& unit : units_) {
        if (unit.activity_id != from) continue;
        unit.activity_id = to;
        // Another service: its path (PROBABLE: AssignService with an empty
        // NewPathLoad takes the new service's own path).
        const auto* service = activity_ && to.first != from.first ? activity_->service(to.first) : nullptr;
        if (service && !service->path.empty() && unit.role != Role::standing) {
            const auto error = give_activity_path(unit, *service);
            std::cout << trf("activity: train %u %u on the path of %s", to.first, to.second, service->name.c_str())
                      << (error.empty() ? std::string() : ": " + error) << std::endl;
        }
    }
}

float TrainView::distance_to(const Unit& unit, const glm::vec3& point) const {
    if (unit.current.empty()) return 0.0f;
    float nearest = std::numeric_limits<float>::max();
    const auto consider = [&](const simulation::TrackPoint& p) {
        const glm::vec3 at = local(p);
        nearest = (std::min)(nearest, glm::length(glm::vec2{at.x - point.x, at.z - point.z}));
    };
    for (std::size_t i = 0; i < unit.current.size(); i += 4) consider(unit.current[i].front);
    consider(unit.current.back().rear);
    return nearest;
}

bool TrainView::train_near(const Unit& unit, const float range) const {
    if (units_.empty() || &unit == &units_.front()) return true;
    if (camera_eye_ && distance_to(unit, *camera_eye_) <= range) return true;
    return distance_to_player(unit) <= range;
}

void TrainView::let_go_far_shapes(renderer::ModelLibrary& library) {
    const auto now = std::chrono::steady_clock::now();
    if (now - shapes_checked_ < std::chrono::seconds(1)) return;
    shapes_checked_ = now;
    std::unordered_set<std::string> needed;
    for (const auto& unit : units_) {
        if (!train_near(unit, train_keep_range)) continue;
        for (const auto& car : unit.cars) {
            needed.insert(car.shape.key());
            for (const auto& path : car.freight_shapes) needed.insert(path.key());
            for (const auto& path : car.cargo_paths) needed.insert(path.key());
        }
    }
    // A shape asked for that is neither in the library nor on its way there
    // (the library could not make its model, or something let it go before
    // the cars had it) is asked again, a few times at most: else every car of
    // that shape stayed undrawn for the rest of the game.
    for (auto it = train_shapes_.begin(); it != train_shapes_.end();) {
        const auto& key = it->first;
        if (library.find(it->second)) {
            shape_retries_.erase(key);
            ++it;
            continue;
        }
        if (library.pending(it->second) || shape_loads_.contains(key) || freight_loads_.contains(key) || shapes_failed_.contains(key)) {
            ++it;
            continue;
        }
        if (const int tries = ++shape_retries_[key]; tries > 3) {
            std::cout << trf("train shape '%s': still not made after %d tries, left out", it->second.str().c_str(), tries - 1) << std::endl;
            shapes_failed_.insert(key);
            ++it;
            continue;
        }
        std::cout << trf("train shape '%s': lost on its way to the library, asked again", it->second.str().c_str()) << std::endl;
        shapes_asked_.erase(key);
        for (auto& unit : units_) {
            for (auto& car : unit.cars) {
                if (car.shape.key() == key) car.requested = false;
                for (const auto& path : car.freight_shapes)
                    if (path.key() == key) car.freight_requested = false;
            }
        }
        it = train_shapes_.erase(it);
    }
    std::size_t dropped = 0;
    for (auto it = train_shapes_.begin(); it != train_shapes_.end();) {
        // Only a loaded one: one on its way is looked at again once it is in.
        if (needed.contains(it->first) || !library.find(it->second)) {
            ++it;
            continue;
        }
        // A shape the route places too (a static car) stays: the route lets
        // it go with its tiles.
        if (!shape_keeper_ || !shape_keeper_(it->first)) library.remove(it->second);
        shapes_asked_.erase(it->first);
        for (auto& unit : units_) {
            for (auto& car : unit.cars) {
                if (car.shape.key() == it->first) car.requested = false;
                for (const auto& path : car.freight_shapes)
                    if (path.key() == it->first) car.freight_requested = false;
            }
        }
        it = train_shapes_.erase(it);
        ++dropped;
    }
    if (dropped > 0)
        std::cout << trf("trains: %zu shapes of trains farther than %g m let go", dropped, static_cast<double>(train_keep_range)) << std::endl;
}

std::unordered_set<std::string> TrainView::shapes_in_use() const {
    std::unordered_set<std::string> used;
    if (cab_) used.insert(cab_->shape().key());
    if (visit_cab_) used.insert(visit_cab_->shape().key());
    for (const auto& unit : units_) {
        if (!train_near(unit, train_keep_range)) continue;
        for (const auto& car : unit.cars) {
            if (!car.shape.empty()) used.insert(car.shape.key());
            for (const auto& path : car.freight_shapes) used.insert(path.key());
            for (const auto& path : car.cargo_paths) used.insert(path.key());
        }
    }
    for (const auto& [_, cab] : board_cabs_)
        if (cab) used.insert(cab->shape().key());
    return used;
}

float TrainView::distance_to_player(const Unit& unit) const {
    const auto& player = units_.front();
    if (&unit == &player || unit.current.empty() || player.current.empty()) return 0.0f;
    const glm::vec3 centre = local(player.current.front().front);
    float nearest = std::numeric_limits<float>::max();
    for (const auto& end : {unit.current.front().front, unit.current.back().rear}) {
        const glm::vec3 at = local(end);
        nearest = (std::min)(nearest, glm::length(glm::vec2{at.x - centre.x, at.z - centre.z}));
    }
    return nearest;
}

TrainView::Loading TrainView::loading() const {
    Loading result;
    result.cab = starts_in_cab_;
    if (!pending_load_.empty() || !pending_situation_.empty() || !pending_trains_.empty() || pending_activity_) {
        result.settled = false;
        return result;
    }
    if (!loaded()) return result;
    if (pending_path_ || (placed() && start_view_ != StartView::none && units_.front().role == Role::driven)) result.settled = false;
    // The trains within 2 km of the player's (a scenario's far stations load
    // behind the game, out of sight).
    for (const auto& unit : units_) {
        if (distance_to_player(unit) >= 2000.0f) continue;
        for (const auto& car : unit.cars) {
            if (car.requested && shape_loads_.contains(car.shape.key())) ++result.pending;
        }
    }
    result.pending += freight_loads_.size();
    if (starts_in_cab_ && cab_ && !cab_->loaded()) ++result.pending;
    return result;
}

const simulation::Train* TrainView::train() const noexcept {
    return loaded() ? units_.front().train.get() : nullptr;
}

bool TrainView::is_player(const std::uint64_t id) const noexcept {
    return loaded() && units_.front().role == Role::driven && units_.front().train->id() == id;
}

simulation::Train& TrainView::driven() {
    return *units_.front().train;
}

const simulation::Train& TrainView::driven() const {
    return *units_.front().train;
}

glm::vec3 TrainView::local(const simulation::TrackPoint& point) const {
    return {
        static_cast<float>((point.tile_x - origin_.tile_x) * simulation::tile_size + point.x - origin_.x),
        static_cast<float>(point.y - origin_.y),
        static_cast<float>((point.tile_z - origin_.tile_z) * simulation::tile_size + point.z - origin_.z),
    };
}

glm::vec3 TrainView::local(const formats::RoutePosition& position) const {
    return local(simulation::TrackPoint{
        .tile_x = position.tile_x, .tile_z = position.tile_z, .x = position.x, .y = position.y, .z = position.z});
}

std::string TrainView::make_unit(const std::string_view consist_name, Unit& unit,
                                 std::vector<std::unique_ptr<formats::WagonDefinition>>& stock, const UnitSpawn spawn) const {
    // A .con file anywhere on disk (Track control's "Browse..."), else RTS's
    // lookup (CONSISTS_RTS, then CONSISTS) or a virtual path. The cars come
    // from the content's TRAINSET either way.
    formats::ConsistDefinition consist;
    const std::filesystem::path file(std::u8string(consist_name.begin(), consist_name.end()));
    std::error_code file_error;
    if (file.is_absolute() && std::filesystem::is_regular_file(file, file_error)) {
        std::ifstream input(file, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(input)), {});
        consist = formats::parse_consist(bytes);
        if (consist.name.empty()) {
            const auto stem = file.stem().u8string();
            consist.name = std::string(stem.begin(), stem.end());
        }
    } else if (auto own = activity_consist(consist_name)) {
        consist = std::move(*own);
    } else {
        consist = formats::load_consist(*vfs_, consist_name);
    }
    if (!consist.ok()) return "consist '" + std::string(consist_name) + "': " + consist.error;
    return make_unit_from(consist.name, consist.entries, unit, stock, {}, {}, spawn);
}

std::uint32_t TrainView::new_car_key() const {
    return car_registry_.create().value;
}

std::uint32_t TrainView::car_for_server_uid(const std::uint32_t uid, const std::set<std::uint32_t>& taken) const {
    return car_registry_.for_server_uid(uid, taken).value;
}

void TrainView::release_cars(const std::vector<std::uint32_t>& keys) {
    for (const auto key : keys) {
#ifdef OPENRTS_HAS_RMLUI
        if (displays_) displays_->forget(key);
#endif
        // What this view kept by the car (its cab, the car view's place):
        // nothing is left that a later car could be taken for; the cab views
        // still drawing it keep a copy of its state (step 3: the state is
        // the car's), before the car and its components go.
        drop_board_cab(key);
        car_view_memory_.erase(key);
        if (const auto* parts = car_registry_.find_components(simulation::CarId{key})) {
            for (auto* view : {cab_.get(), visit_cab_.get()})
                if (view && view->bound_to(&parts->cab)) view->unbind_state();
        }
        car_registry_.release(simulation::CarId{key});
    }
}

void TrainView::clear_preview_units() {
    // A preview's cars are this world's only while shown.
    std::vector<std::uint32_t> gone;
    for (const auto& unit : preview_units_)
        for (const auto& car : unit.cars) gone.push_back(car.key);
    preview_units_.clear();
    for (const auto key : gone) car_registry_.release(simulation::CarId{key});
}

simulation::CarComponents& TrainView::components_of(const Car& car) const {
    const simulation::CarId id{car.key};
    if (car_registry_.alive(id)) return car_registry_.components(id);
    // Not a car of this world (none should be): nothing, nothing kept.
    no_components_ = {};
    return no_components_;
}

simulation::CarDoors& TrainView::doors_of(const Car& car) const {
    return components_of(car).doors;
}

simulation::CarLights& TrainView::lights_of(const Car& car) const {
    return components_of(car).lights;
}

simulation::CarPantographs& TrainView::pantographs_of(const Car& car) const {
    return components_of(car).pantographs;
}

simulation::CarSounds& TrainView::sounds_of(const Car& car) const {
    return components_of(car).sounds;
}

std::unique_ptr<CabView> TrainView::make_cab(const Car& car, const bool engine_path) const {
    auto cab = CabView::create(*vfs_, *car.definition,
                               formats::wagon_path(car.folder, car.definition->name, engine_path || car.definition->engine.has_value()));
    // Its state is the car's (step 3): a view made anew finds the doors and
    // windows as they were left.
    if (cab && car_registry_.alive(simulation::CarId{car.key})) cab->bind_state(components_of(car).cab);
    return cab;
}

void TrainView::add_door_frames(const Car& car, std::vector<renderer::NodeAdjustment>& adjustments) const {
    const auto& doors = doors_of(car).doors;
    for (std::size_t k = 0; k < doors.size() && k < car.door_nodes.size(); ++k) {
        const auto& drawn = car.door_nodes[k];
        if (drawn.last_frame > 0.0f) adjustments.push_back({.matrix = drawn.node, .frame = doors[k].open * drawn.last_frame});
    }
}

void TrainView::drop_board_cab(const std::uint32_t key) {
    const auto it = board_cabs_.find(key);
    if (it == board_cabs_.end()) return;
    // Nothing may keep pointing at the cab freed (a later cab at its address
    // was taken for it: the rain on its glass not started again).
    if (listener_cab_ == it->second.get()) listener_cab_ = nullptr;
    if (rain_cab_ == it->second.get()) rain_cab_ = nullptr;
    board_cabs_.erase(it);
}

std::string TrainView::make_unit_from(std::string name, const std::vector<formats::ConsistEntry>& entries, Unit& unit,
                                      std::vector<std::unique_ptr<formats::WagonDefinition>>& stock) const {
    return make_unit_from(std::move(name), entries, unit, stock, {});
}

std::string TrainView::make_unit_from(std::string name, const std::vector<formats::ConsistEntry>& entries, Unit& unit,
                                      std::vector<std::unique_ptr<formats::WagonDefinition>>& stock,
                                      const std::vector<std::uint32_t>& keys,
                                      const std::vector<std::array<float, 4>>& stand_ins, const UnitSpawn spawn) const {
    std::vector<Car> cars;
    std::vector<simulation::CarSetup> setups;
    std::vector<std::uint32_t> made_keys; // ids this call gave
    bool passenger = false;
    for (const auto& entry : entries) {
        auto wagon = std::make_unique<formats::WagonDefinition>(
            formats::load_wagon(*vfs_, entry.folder, entry.name, entry.engine, stock_rules()));
        // Not here, in a network game's train: a stand-in of its size.
        bool stand_in = false;
        if (const auto k = cars.size(); !wagon->ok() && k < stand_ins.size()) {
            const auto& size = stand_ins[k];
            std::cout << trf("train \"%s\" car %zu: %s/%s is not here (%s): a dark box of its size in its place", name.c_str(), k + 1,
                             entry.folder.c_str(), entry.name.c_str(), wagon->error.c_str())
                      << std::endl;
            wagon = std::make_unique<formats::WagonDefinition>(formats::stand_in_wagon(size[0], size[1], size[2], size[3]));
            stand_in = wagon->ok();
        }
        if (!wagon->ok()) {
            // Not made: the ids given to its cars so far were never a car's.
            for (const auto key : made_keys) car_registry_.release(simulation::CarId{key});
            return entry.folder + "/" + entry.name + ": " + wagon->error;
        }
        passenger = passenger || formats::carries_passengers(*wagon);
        // The cargo's mass rides with the car (RTS counts it in the car's mass).
        for (const auto& f : entry.freight) wagon->mass += (std::max)(f.mass, 0.0f);
        Car car;
        car.definition = wagon.get();
        const auto index = cars.size();
        // The key given (restored from a saved game, the server's car) when
        // this world holds it; another the world restores; else a new car.
        if (index < keys.size() && keys[index] != 0 && car_registry_.alive(simulation::CarId{keys[index]})) {
            car.key = keys[index];
        } else {
            car.key = index < keys.size() && keys[index] != 0 ? car_registry_.restore(simulation::CarId{keys[index]}).value
                                                              : new_car_key();
            made_keys.push_back(car.key);
        }
        // Its doors, lights and pantographs as a car new here has them (the
        // doors read with its shape: fit_shapes), whatever its id's were
        // before (a train put back).
        {
            auto& made = components_of(car);
            made.doors = {};
            made.lights = {};
            made.pantographs = {};
        }
        car.uid = entry.uid;
        car.folder = entry.folder;
        car.file = entry.name;
        car.engine = entry.engine;
        car.flipped = entry.flipped;
        car.cold = entry.cold;
        car.freight = entry.freight;
        // Its loading (RTSCargo.dat's WagonType for its file), its mass empty.
        car.base_mass = wagon->mass;
        if (cargo_catalog_) {
            if (const auto* loading = cargo_catalog_->descriptions.find(entry.name + (entry.engine ? ".eng" : ".wag")))
                car.cargo.emplace(loading, std::array<float, 3>{wagon->width, wagon->height, wagon->length});
        }
        // FreightAnimShape: in the car's folder, else TRAINS\OBJECTS, else GLOBAL\SHAPES.
        const auto freight_path = [&](const std::string& shape) {
            for (const std::string base : {"TRAINS/TRAINSET/" + entry.folder + "/", std::string("TRAINS/OBJECTS/"), std::string("GLOBAL/SHAPES/")}) {
                if (shape.empty()) break;
                if (auto path = core::VirtualPath::parse(base + shape); path && assets::exists(*vfs_, *path)) return *path;
            }
            return core::VirtualPath{};
        };
        for (const auto& f : entry.freight) car.freight_shapes.push_back(f.remove ? core::VirtualPath{} : freight_path(f.shape));
        // The .wag's own FreightAnim (loaded cars' cargo, details, shadows:
        // never drawn till 2026-12-04, testers: "груза нет" on loaded
        // gondolas), unless the consist takes it off (FreightAnimRemove).
        const auto file_name = [](std::string_view path) {
            const auto slash = path.find_last_of("/\\");
            return slash == std::string_view::npos ? path : path.substr(slash + 1);
        };
        const bool removed = std::any_of(entry.freight.begin(), entry.freight.end(), [&](const formats::ConsistFreight& f) {
            return f.remove && (f.shape.empty() || file_name(f.shape) == file_name(wagon->freight_shape));
        });
        if (!removed) {
            if (auto path = freight_path(wagon->freight_shape); !path.str().empty()) {
                car.wag_freight = car.freight_shapes.size();
                car.freight_shapes.push_back(std::move(path));
            }
        }
        car.shape = core::VirtualPath::parse("TRAINS/TRAINSET/" + entry.folder + "/" + wagon->shape).value_or(core::VirtualPath{});
        car.stand_in = stand_in;
        if (stand_in) {
            car.shape = core::VirtualPath::parse(renderer::car_box_path(wagon->width, wagon->height, wagon->length))
                            .value_or(core::VirtualPath{});
        }
        setups.push_back({.definition = wagon.get(),
                          .id = simulation::CarId{car.key},
                          .flipped = entry.flipped,
                          .handbrake = entry.handbrake ? *entry.handbrake / 100.0f : 0.0f,
                          .shoes = entry.shoes});
        stock.push_back(std::move(wagon));
        cars.push_back(std::move(car));
    }
    unit.name = std::move(name);
    unit.freight = !passenger;
    unit.cars = std::move(cars);
    if (car_spawning_ && spawn.ask) {
        // The cars' data before the train is built (mods/train_spawn.hpp,
        // the server's steps): in single player the mods' say
        // (trains.Spawning), then the train built from what stands; one that
        // does not build as the mods changed it is built without their changes.
        mods::SpawnTrain draft{.name = unit.name};
        for (std::size_t i = 0; i < unit.cars.size(); ++i) {
            const auto& car = unit.cars[i];
            draft.cars.push_back({.number = car.key,
                                  .file = setups[i].definition,
                                  .name = car.folder + "\\" + car.file + (car.engine ? ".eng" : ".wag"),
                                  .flipped = car.flipped});
        }
        const auto outcome = car_spawning_(draft, [&](const std::vector<const formats::WagonDefinition*>& now, std::string& why) {
            auto own = setups;
            for (std::size_t i = 0; i < own.size() && i < now.size(); ++i) own[i].definition = now[i];
            unit.train = std::make_unique<simulation::Train>(std::move(own));
            // Where it is to stand is known: one that does not fit there is not built.
            return !spawn.place || unit.train->place(*network_, spawn.place->node, spawn.place->offset, spawn.place->forward, &why);
        });
        for (const auto& note : outcome.notes) std::cout << note << std::endl;
        if (outcome.without_mods)
            std::cout << trf("a train does not build as the mods changed it before it was made (%s): it is built without their changes",
                             outcome.refused.c_str())
                      << std::endl;
        if (!outcome.built) {
            // Not made: the ids given to its cars were never a car's.
            for (const auto key : made_keys) car_registry_.release(simulation::CarId{key});
            unit.train.reset();
            return outcome.error;
        }
    } else {
        unit.train = std::make_unique<simulation::Train>(std::move(setups));
    }
    unit.train->set_cant_reference(limits_->route_limit());
    // Its ЭПТ's own pace (a new train, a new one).
    unit.train->scatter_ep_fill(std::random_device{}());
    // The consist's PlaceDrag (RTS 0x477928): the cars' chocks from the start.
    for (std::size_t i = 0; i < entries.size() && i < unit.cars.size(); ++i)
        if (entries[i].place_drag != 0) unit.train->set_car_flags(i, simulation::Train::CarFlags::chocks, entries[i].place_drag, true);
    unit.train->set_coupler_substeps(static_cast<std::uint32_t>(substeps_));
    if (!realistic_air_loaded_) {
        // As last chosen (2026-11-17, testers: it had to be set again every
        // run); in a network game too (each player's own train runs on his
        // computer; testers 2026-11-21: the preset was lost on every login
        // and set again in the cab, which charged the pipe over a cab change).
        realistic_air_loaded_ = true;
        realistic_air_ = remembered("realistic_air").value_or("1") == "1";
    }
    if (!distributor_stability_loaded_) {
        distributor_stability_loaded_ = true;
        distributor_stability_ = remembered("distributor_stability").value_or("0") == "1";
        ptr_resistance_ = remembered("ptr_resistance").value_or("0") == "1";
        axle_dynamics_ = remembered("axle_dynamics").value_or("0") == "1";
    }
    unit.train->set_resistance_model(ptr_resistance_ ? simulation::ResistanceModel::ptr : simulation::ResistanceModel::msts);
    unit.train->set_axle_dynamics(axle_dynamics_);
    unit.train->set_distributor_stability(distributor_stability_);
    // The couplers as last chosen: the first train of a run is made before
    // the first update reads the brake choices, and it ran with RTS's
    // couplers (no swing counted) until a change in the Train window applied
    // them again (testers 2026-12-17: the swing only after another
    // condition was chosen).
    if (!own_brakes_loaded_ && !couplers_loaded_) {
        couplers_loaded_ = true;
        own_couplers_ = std::clamp(std::atoi(remembered("own_couplers").value_or("0").c_str()), 0, 1);
        passenger_gear_ = std::clamp(std::atoi(remembered("passenger_gear").value_or("0").c_str()), 0, 2);
    }
    unit.train->set_coupler_model(own_couplers_ == 1 ? simulation::CouplerModel::openrts : simulation::CouplerModel::rts);
    unit.train->set_passenger_draft_gear(passenger_draft_gear(passenger_gear_));
    unit.train->set_freight_auto_mode(freight_auto_mode_ && realistic_air_);
    unit.train->set_physical_air(physical_air_ && realistic_air_);
    unit.train->set_derailment(derailment_now());
    return {};
}

std::string TrainView::load(const std::string_view consist_name) {
    Unit unit;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    if (auto error = make_unit(consist_name, unit, stock); !error.empty()) return error;
    if (start_chocks_ && unit.train && !unit.train->cars().empty()) {
        bool own = false;
        for (const auto& car : unit.train->cars()) own = own || (car.chocks & (simulation::chock_front | simulation::chock_rear)) != 0;
        if (!own) {
            unit.train->set_car_flags(0, simulation::Train::CarFlags::chocks, simulation::chock_front, true);
            unit.train->set_car_flags(unit.train->cars().size() - 1, simulation::Train::CarFlags::chocks, simulation::chock_rear, true);
            std::cout << tr("train: on chocks at its front and rear (--chocks; its consist puts none)") << std::endl;
        }
    }
    std::vector<std::uint32_t> gone;
    for (const auto& old : units_) {
        dispatcher_->clear(old.train->id());
        for (const auto& car : old.cars) gone.push_back(car.key);
    }
    consist_ = unit.name;
    units_.clear();
    release_cars(gone);
    stock_ = std::move(stock);
    number_cars(unit);
    unit.role = Role::driven;
    driver_ = simulation::attach_keyboard_driver(*unit.train);
    units_.push_back(std::move(unit));
    fresh_train_ = true;
    attach_legacy();
    follow_id_ = 0;
    joints_ = junctions_ = coupler_breaks_ = derailments_ = 0;
    end_of_track_ = false;
    return {};
}

std::string TrainView::place(const std::uint32_t node, const double offset, const bool forward) {
    if (!loaded()) return "no consist loaded";
    std::string error;
    if (!driven().place(*network_, node, offset, forward, &error)) return error;
    units_.front().settle();
    accumulator_ = 0.0;
    return {};
}

const formats::TrainPath* TrainView::find_path(const std::string_view name) const {
    if (paths_.empty()) return nullptr;
    if (name.empty()) return &paths_.front();
    const auto wanted = lower(std::string(name));
    for (const auto& path : paths_) {
        if (lower(path.file) == wanted || lower(path.id) == wanted || lower(path.name) == wanted) return &path;
    }
    return nullptr;
}

std::optional<simulation::TrackLocation> TrainView::rear_towards(const std::uint32_t node, const double offset,
                                                                 const glm::vec3& direction) const {
    simulation::TrackTraveller rear(*network_, node, offset, true);
    auto ahead = rear;
    const auto here = local(rear.pose());
    ahead.move(1.0);
    const bool forward = glm::dot(local(ahead.pose()) - here, direction) >= 0.0f;
    return simulation::TrackLocation{.node = node, .offset = offset, .forward = forward};
}

std::optional<simulation::TrackLocation> TrainView::path_rear(const formats::TrainPath& path) const {
    if (path.nodes.empty() || path.nodes.front().point >= path.points.size()) return std::nullopt;
    const auto& first = path.nodes.front();
    const auto start = path.points[first.point].position;
    const auto location = network_->locate(
        simulation::TrackPoint{.tile_x = start.tile_x, .tile_z = start.tile_z, .x = start.x, .y = start.y, .z = start.z},
        20.0);
    if (!location) return std::nullopt;
    // The first leg: towards the next node's point.
    glm::vec3 direction{0.0f};
    if (first.next != formats::PathNode::invalid && first.next < path.nodes.size()) {
        direction = local(path.points[path.nodes[first.next].point].position) - local(start);
    }
    return rear_towards(location->node, location->offset, direction);
}

std::optional<simulation::TrackLocation> TrainView::placement_rear(const formats::RoutePosition& start,
                                                                   const formats::RoutePosition& heading) const {
    const auto location = network_->locate(
        simulation::TrackPoint{.tile_x = start.tile_x, .tile_z = start.tile_z, .x = start.x, .y = start.y, .z = start.z},
        20.0);
    if (!location) return std::nullopt;
    return rear_towards(location->node, location->offset, local(heading) - local(start));
}

std::string TrainView::place_on_path(const formats::TrainPath& path) {
    if (!loaded()) return "no consist loaded";
    const auto start = path_rear(path);
    if (!start) return "no track at the start of path '" + path.file + "'";
    // The junctions the train will stand over set for the path first, so
    // it is put along the path's own way (testers 2026-12-18: an ЭД2Т stood
    // with its first junctions set elsewhere).
    if (!network_game_) {
        std::string ignored;
        if (const auto plan = simulation::plan_from_path(*network_, path, &ignored)) {
            if (const auto built = simulation::build_route(*network_, *plan); built.ok()) {
                for (const auto& j : built.legs.front().junctions) {
                    if (j.distance > driven().length() + 50.0) break;
                    network_->throw_junction(j.junction, j.branch);
                }
            }
        }
    }
    const simulation::TrackTraveller rear(*network_, start->node, start->offset, start->forward);
    // The front is a train length further on: the rear stands at the path
    // start (MSTS explore mode; RTS UNKNOWN).
    auto front = rear;
    front.move(driven().length(), simulation::JunctionMode::plain, placement_owner);
    // OPENRTS_TEST_PLACE=<node>,<offset>,<0|1> (automated runs): the front
    // put there instead (the path still the train's route).
    if (const char* at = std::getenv("OPENRTS_TEST_PLACE")) {
        unsigned node = 0;
        double offset = 0.0;
        int forward = 1;
        double then = 0.0; // ,<m>: moved on that far along the switches as set, then turned round
        if (std::sscanf(at, "%u,%lf,%d,%lf", &node, &offset, &forward, &then) >= 3) {
            front = simulation::TrackTraveller(*network_, node, offset, forward != 0);
            if (then > 0.0) {
                front.move(then, simulation::JunctionMode::plain, placement_owner);
                front = simulation::TrackTraveller(*network_, front.node(), front.offset(), !front.forward());
            }
        }
    }
    auto error = place(front.node(), front.offset(), front.forward());
    if (!error.empty()) return error;
    placed_path_ = path.file;
    placed_route_.reset();
    placed_train_ = units_.front().train->id();
    // The path is the train's route (testers 2026-12-18): the dispatcher
    // sets its junctions and opens its signals ahead as in an activity; the
    // player drives. A train taken off it has nothing held for it.
    if (!network_game_) {
        if (const auto routed = assign_route_path(placed_train_, path); !routed.empty())
            std::cout << trf("path %s: its junctions are not set by the dispatcher: %s", path.file.c_str(), routed.c_str()) << '\n';
    }
    savpe_.reset(); // a new route (its clip, if any, plays to its end)
    message_ = path.name.empty() ? trf("on path %s", path.file.c_str()) : trf("on path %s (%s)", path.file.c_str(), path.name.c_str());
    return {};
}

std::optional<simulation::TrackTraveller> TrainView::ahead() const {
    if (!placed()) return std::nullopt;
    const double speed = driven().speed();
    const bool backward = speed < -0.1 || (std::abs(speed) <= 0.1 && driver_ && driver_->reverser < 0);
    if (!backward) return driven().front_end();
    const auto rear = driven().rear_end();
    if (!rear) return std::nullopt;
    return simulation::TrackTraveller(*network_, rear->node(), rear->offset(), !rear->forward());
}

glm::vec3 TrainView::head_position() const {
    if (!loaded() || units_.front().current.empty()) return {};
    return pose(units_.front(), 0).front;
}

std::vector<const simulation::Train*> TrainView::trains() const {
    std::vector<const simulation::Train*> result;
    for (const auto& unit : units_) {
        if (unit.train && unit.train->placed()) result.push_back(unit.train.get());
    }
    return result;
}

void TrainView::select_path(const formats::TrainPath& path) {
    path_choice_ = static_cast<int>(&path - paths_.data());
    pending_path_ = true;
}

void TrainView::request_models(renderer::ModelLibrary& library) {
    const auto load_cab = [&](CabView* cab, bool& requested, std::future<renderer::StreamedModelAsset>& loading) {
        if (!cab) return;
        if (!requested && !library.find(cab->shape())) {
            requested = true;
            loading = std::async(std::launch::async, [vfs = vfs_, path = cab->shape()] {
                const core::LoadSlot load_slot; // the loading threads' budget
                auto asset = renderer::load_model_asset(*vfs, path, {});
                asset.cab_view = true; // drawn in the cab's pass
                return asset;
            });
        }
        if (loading.valid() && loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto asset = loading.get();
            if (asset.ok()) {
                library.add(std::move(asset));
            } else {
                std::cout << trf("cab shape '%s': %s", cab->shape().str().c_str(), asset.error.c_str()) << '\n';
            }
        }
        if (!cab->bound()) {
            if (auto* model = library.find(cab->shape()); model && model->rig()) cab->bind(*model->rig());
        }
    };
    load_cab(cab_.get(), cab_requested_, cab_loading_);
    load_cab(visit_cab_.get(), visit_requested_, visit_loading_);
    // The next cars' rooms he may see into (update_neighbour_rooms).
    for (const auto key : neighbour_room_keys_) {
        const auto at = find_car(key);
        if (!at || at->first != 0) continue;
        if (auto* room = car_cab(0, at->second, false); room && room != cab_.get() && room != visit_cab_.get())
            load_cab(room, room_loads_[key].requested, room_loads_[key].loading);
    }
    std::vector<Car*> all;
    for (auto& unit : units_) {
        for (auto& car : unit.cars) all.push_back(&car);
    }
    // A few loads at once, the nearest trains first: a scenario's fifty
    // trains asking for their 150 shapes at once kept the world around the
    // player from loading.
    constexpr std::size_t loads_at_once = 6;
    std::size_t on_the_way = freight_loads_.size() + shape_loads_.size();
    std::vector<std::pair<float, Unit*>> nearest;
    for (auto& unit : units_) {
        // Far trains are not loaded (and let go of what they had).
        if (!train_near(unit, train_load_range)) continue;
        nearest.emplace_back(camera_eye_ ? (std::min)(distance_to(unit, *camera_eye_), distance_to_player(unit)) : distance_to_player(unit),
                             &unit);
    }
    std::stable_sort(nearest.begin(), nearest.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [distance, unit] : nearest) {
        (void)distance;
        for (auto& car : unit->cars) {
            if (on_the_way >= loads_at_once) break;
            if (!car.requested && !car.shape.empty() && !library.find(car.shape)
                // One load per shape for all the trains: the others wait for
                // it till the library has made it. (Asked again while a loaded
                // one waited in the library's queue, a scenario's 1700 cars
                // loaded the same shapes over and over.)
                && shapes_asked_.insert(car.shape.key()).second) {
                car.requested = true;
                train_shapes_.emplace(car.shape.key(), car.shape);
                shape_loads_.emplace(car.shape.key(), std::async(std::launch::async, [vfs = vfs_, path = car.shape] {
                    const core::LoadSlot load_slot; // the loading threads' budget
                    return renderer::load_model_asset(*vfs, path, {});
                }));
                ++on_the_way;
            }
            // Objects fastened to cars (FreightAnim): one load per shape for
            // all the cars (once a load per car: 500 coal cars, 500 loads of
            // the coal).
            if (car.freight_requested || on_the_way >= loads_at_once) continue;
            car.freight_requested = true;
            for (const auto& path : car.freight_shapes) {
                if (path.str().empty() || library.find(path) || !shapes_asked_.insert(path.key()).second) continue;
                train_shapes_.emplace(path.key(), path);
                freight_loads_.emplace(path.key(), std::async(std::launch::async, [vfs = vfs_, path] {
                    const core::LoadSlot load_slot; // the loading threads' budget
                    return renderer::load_model_asset(*vfs, path, {});
                }));
                ++on_the_way;
            }
        }
    }
    // The cargo loaded at pickups: its piles and objects (cargo_view.hpp).
    for (const auto& path : std::exchange(cargo_wanted_, {})) {
        if (library.find(path) || !shapes_asked_.insert(path.key()).second) continue;
        train_shapes_.emplace(path.key(), path);
        freight_loads_.emplace(path.key(), std::async(std::launch::async, [vfs = vfs_, path] { const core::LoadSlot load_slot; return renderer::load_model_asset(*vfs, path, {}); }));
    }
    const auto take_loaded = [&](auto& loads, const char* failed_text) {
        for (auto it = loads.begin(); it != loads.end();) {
            if (!it->second.valid() || it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            auto asset = it->second.get();
            if (!asset.ok()) {
                const auto known = train_shapes_.find(it->first);
                const auto name = known != train_shapes_.end() ? known->second.str() : it->first;
                std::cout << trf(failed_text, name.c_str(), asset.error.c_str()) << '\n';
                shapes_failed_.insert(it->first);
            } else if (!library.find(asset.source_path)) {
                library.add(std::move(asset));
            }
            it = loads.erase(it);
        }
    };
    take_loaded(freight_loads_, "freight shape '%s': %s");
    take_loaded(shape_loads_, "train shape '%s': %s");
    let_go_far_shapes(library);
}

// From the shape: bogie positions and wheel nodes (RTS 0x4F0BC8: BOGIE* and
// WHEELS* nodes; bogies sorted by z), and the lift that puts the wheels on
// the rail head.
void TrainView::fit_shapes(renderer::ModelLibrary& library) {
    for (auto& unit : units_) {
    for (std::size_t i = 0; i < unit.cars.size(); ++i) {
        auto& car = unit.cars[i];
        if (car.fitted) continue;
        auto* model = library.find(car.shape);
        if (!model || !model->rig()) continue;
        car.fitted = true;
        const auto& rig = *model->rig();
        const auto node_height = [&](std::size_t m) {
            float y = 0.0f;
            for (std::size_t guard = 0; m < rig.nodes.size() && guard <= rig.nodes.size(); ++guard) {
                y += rig.nodes[m].values[10];
                const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                if (parent < 0) break;
                m = static_cast<std::size_t>(parent);
            }
            return y;
        };
        float front_z = 0.0f;
        float rear_z = 0.0f;
        int bogies = 0;
        // The lift from the first node of each WHEELS* name: a shape may keep
        // more of the same names further on, the far distance levels' own
        // (the ЭД4МК-0051's head car: a third set at 0.31 m against the
        // drawn 0.51 m; the lowest of all made it ride 0.2 m above the
        // rails, testers 2026-11-29). The nearest level's come first.
        std::vector<std::string> wheel_names;
        std::optional<float> lowest_axle, lowest_any;
        std::size_t axle_node = rig.nodes.size();
        for (std::size_t m = 0; m < rig.nodes.size(); ++m) {
            const auto name = lower(rig.nodes[m].name);
            if (name.starts_with("wheels")) {
                car.wheels.push_back(static_cast<std::int32_t>(m));
                const float y = node_height(m);
                lowest_any = lowest_any ? (std::min)(*lowest_any, y) : y;
                if (std::find(wheel_names.begin(), wheel_names.end(), name) == wheel_names.end()) {
                    wheel_names.push_back(name);
                    if (!lowest_axle || y < *lowest_axle) {
                        lowest_axle = y;
                        axle_node = m;
                    }
                }
            }
            if (name.starts_with("pantograph")) {
                // RTS 0x4F0BC8: PANTOGRAPHTOP / MIDDLE / BOTTOM, the number,
                // then an optional A or B (the ED9M's PANTOGRAPHBOTTOM1A).
                // Numbers 1..8 (RTS's PantoNum); until 2026-12-03 openRTS
                // took 5..8 as 1, and then by where they stand as 1 or 2, so
                // 5 rose with 7 and 6 with 8 (testers).
                std::size_t end = name.size();
                if (end > 0 && (name[end - 1] == 'a' || name[end - 1] == 'b')) --end;
                std::size_t start = end;
                while (start > 0 && name[start - 1] >= '0' && name[start - 1] <= '9') --start;
                const int number = start < end ? std::atoi(name.substr(start, end - start).c_str()) : 1;
                const bool named = start < end && number >= 1 && number <= static_cast<int>(simulation::pantograph_count);
                const auto n = static_cast<std::uint8_t>(named ? number : 1);
                // ExcludePantograph (an engine's): RTS leaves a part whose
                // name has an excluded number out of the pantographs here,
                // by the name before the numbering by place, DLL or none
                // (0x4F0BC8); it never moves. The ВЛ80С's booster (both
                // excluded) kept its pantograph down in RTS, in openRTS it
                // rose with the rear one (testers 2026-12-10).
                if (named && car.definition && car.definition->engine &&
                    (car.definition->engine->exclude_pantographs & (1u << (number - 1))) != 0)
                    continue;
                car.pantograph_nodes.emplace_back(static_cast<std::int32_t>(m), n);
                if (name.find("bottom") != std::string::npos || car.pantograph_z[n - 1] == 0.0f) {
                    car.pantograph_z[n - 1] = rig.nodes[m].values[11];
                }
            }
            if (name.starts_with("bogie")) {
                const float z = rig.nodes[m].values[11];
                if (bogies == 0) {
                    front_z = rear_z = z;
                } else {
                    front_z = (std::max)(front_z, z);
                    rear_z = (std::min)(rear_z, z);
                }
                ++bogies;
                car.bogies.emplace_back(static_cast<std::int32_t>(m), false);
            }
        }
        for (auto& [matrix, front] : car.bogies) {
            front = rig.nodes[static_cast<std::size_t>(matrix)].values[11] >= (front_z + rear_z) * 0.5f;
        }
        {
            // The rest matrices, as the renderer chains them (row vectors
            // stored: each row an axis's image).
            const auto rest_of = [&](std::size_t m) {
                glm::mat4 result{1.0f};
                for (std::size_t guard = 0; m < rig.nodes.size() && guard <= rig.nodes.size(); ++guard) {
                    const auto& v = rig.nodes[m].values;
                    glm::mat4 node{1.0f};
                    node[0] = glm::vec4{v[0], v[1], v[2], 0.0f};
                    node[1] = glm::vec4{v[3], v[4], v[5], 0.0f};
                    node[2] = glm::vec4{v[6], v[7], v[8], 0.0f};
                    node[3] = glm::vec4{v[9], v[10], v[11], 1.0f};
                    result = node * result;
                    const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                    if (parent < 0) break;
                    m = static_cast<std::size_t>(parent);
                }
                return result;
            };
            const auto under_bogie = [&](std::size_t m) {
                for (std::size_t guard = 0; m < rig.parents.size() && guard <= rig.nodes.size(); ++guard) {
                    const auto parent = rig.parents[m];
                    if (parent < 0 || static_cast<std::size_t>(parent) >= rig.nodes.size()) return false;
                    m = static_cast<std::size_t>(parent);
                    if (lower(rig.nodes[m].name).starts_with("bogie")) return true;
                }
                return false;
            };
            car.bogie_rest.clear();
            for (const auto& [matrix, front] : car.bogies) car.bogie_rest.push_back(rest_of(static_cast<std::size_t>(matrix)));
            car.wheel_rest.clear();
            car.wheel_loose.clear();
            for (const auto wheel : car.wheels) {
                car.wheel_rest.push_back(rest_of(static_cast<std::size_t>(wheel)));
                car.wheel_loose.push_back(!under_bogie(static_cast<std::size_t>(wheel)));
            }
        }
        // RTS numbers pantographs 1 and 2 by where they stand, not by their
        // names (0x4F0BC8): towards the shape's rear (z < 0) is 1, towards its
        // front 2. So the ED9M's motor car, one pantograph named 1 in its
        // front half, has pantograph 2, and the same car turned (_MR) has 1;
        // its DLL raises them by these numbers. Each part goes by where its
        // chain's base stands in the whole shape (its topmost PANTOGRAPH*
        // ancestor, through every parent's turn and shift): one pantograph
        // whose parts are named 1 and 2 is one number (the ВЛ80Т's sections:
        // a base named 2 with arms named 1 under it; testers 2026-11-21: the
        // rear switch raised parts of the front one), and an arm with a z of
        // its own stays with its base.
        {
            // A node's origin in the shape (row vectors: p * R + T, up the parents).
            const auto shape_point = [&](std::size_t m) {
                float p[3] = {0.0f, 0.0f, 0.0f};
                for (std::size_t guard = 0; m < rig.nodes.size() && guard <= rig.nodes.size(); ++guard) {
                    const auto& v = rig.nodes[m].values;
                    const float x = p[0] * v[0] + p[1] * v[3] + p[2] * v[6] + v[9];
                    const float y = p[0] * v[1] + p[1] * v[4] + p[2] * v[7] + v[10];
                    const float z = p[0] * v[2] + p[1] * v[5] + p[2] * v[8] + v[11];
                    p[0] = x;
                    p[1] = y;
                    p[2] = z;
                    const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                    if (parent < 0) break;
                    m = static_cast<std::size_t>(parent);
                }
                return p[2];
            };
            const auto base_of = [&](std::size_t m) {
                for (std::size_t guard = 0; guard <= rig.nodes.size(); ++guard) {
                    const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                    if (parent < 0 || static_cast<std::size_t>(parent) >= rig.nodes.size()) break;
                    if (!lower(rig.nodes[static_cast<std::size_t>(parent)].name).starts_with("pantograph")) break;
                    m = static_cast<std::size_t>(parent);
                }
                return m;
            };
            std::array<float, simulation::pantograph_count> z_sum{};
            std::array<int, simulation::pantograph_count> z_count{};
            std::string moved;
            for (auto& [matrix, number] : car.pantograph_nodes) {
                const auto base = base_of(static_cast<std::size_t>(matrix));
                const float z = shape_point(base);
                if (number <= 2) {
                    const std::uint8_t by_place = z < 0.0f ? 1 : 2;
                    if (by_place != number) moved += " " + rig.nodes[static_cast<std::size_t>(matrix)].name + "->" + std::to_string(by_place);
                    number = by_place;
                }
                z_sum[number - 1] += z;
                ++z_count[number - 1];
            }
            for (std::size_t n = 0; n < simulation::pantograph_count; ++n)
                if (z_count[n] > 0) car.pantograph_z[n] = z_sum[n] / static_cast<float>(z_count[n]);
            if (static const bool probe = std::getenv("OPENRTS_PANTO_PROBE") != nullptr; probe) {
                std::cout << "panto probe " << car.shape.str() << ":";
                for (const auto& [matrix, number] : car.pantograph_nodes)
                    std::cout << " " << rig.nodes[static_cast<std::size_t>(matrix)].name << "#" << int(number) << " z " << shape_point(static_cast<std::size_t>(matrix))
                              << " base z " << shape_point(base_of(static_cast<std::size_t>(matrix)));
                std::cout << std::endl;
            }
            if (!moved.empty())
                std::cout << trf("pantographs of %s by where they stand (as RTS):%s", car.shape.str().c_str(), moved.c_str()) << std::endl;
        }
        if (!car.pantograph_nodes.empty()) {
            // The pantographs' own key frames, not the animation's header: the
            // ChS4z's keys run 0..1 in a shape whose animation says 1 frame
            // (frames - 1 gave 0 and they never moved); the ED9M's run in a
            // 250-frame one.
            float last_key = 0.0f;
            for (const auto& animation : rig.animations) {
                for (const auto& node : animation.nodes) {
                    const bool pantograph = std::any_of(car.pantograph_nodes.begin(), car.pantograph_nodes.end(),
                                                        [&](const auto& p) { return p.first == node.matrix_index; });
                    if (!pantograph) continue;
                    for (const auto& key : node.positions) last_key = (std::max)(last_key, static_cast<float>(key.frame));
                    for (const auto& key : node.rotations) last_key = (std::max)(last_key, static_cast<float>(key.frame));
                }
            }
            car.pantograph_frames = last_key > 0.0f ? static_cast<std::uint32_t>(std::lround(last_key)) + 1u
                                                    : model->animation().frame_count;
            // Where each one's head is when up, for its arcs: its highest
            // node at the last frame, and whether that is a pantograph at
            // all. Some shapes move a roof disconnector with a pantograph's
            // channel (the ВЛ80С's PANTOGRAPH*2 at mid-body, a few cm of
            // travel): it draws no arc (testers 2026-11-30: sparks in the
            // middle of the body).
            car.pantograph_wire = 0;
            car.pantograph_head_z = car.pantograph_z;
            std::array<float, simulation::pantograph_count> node_head_z = car.pantograph_z; // its highest node's (the probe)
            if (!rig.animations.empty() && car.pantograph_frames >= 2) {
                const auto down = assets::animate_nodes(rig, 0, 0.0f);
                const auto up = assets::animate_nodes(rig, 0, static_cast<float>(car.pantograph_frames - 1u));
                const auto point = [&](const std::vector<formats::ShapeMatrix>& local, std::size_t m, glm::vec3 p = glm::vec3{0.0f}) {
                    for (std::size_t guard = 0; m < local.size() && guard <= local.size(); ++guard) {
                        const auto& v = local[m].values;
                        p = {p.x * v[0] + p.y * v[3] + p.z * v[6] + v[9], p.x * v[1] + p.y * v[4] + p.z * v[7] + v[10],
                             p.x * v[2] + p.y * v[5] + p.z * v[8] + v[11]};
                        const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                        if (parent < 0) break;
                        m = static_cast<std::size_t>(parent);
                    }
                    return p;
                };
                std::array<float, simulation::pantograph_count> top_down, top_up;
                top_down.fill(-1e9f);
                top_up.fill(-1e9f);
                for (const auto& [matrix, number] : car.pantograph_nodes) {
                    const auto m = static_cast<std::size_t>(matrix);
                    const auto n = static_cast<std::size_t>(number - 1u);
                    top_down[n] = (std::max)(top_down[n], point(down, m).y);
                    const auto head = point(up, m);
                    if (head.y > top_up[n]) {
                        top_up[n] = head.y;
                        car.pantograph_head_z[n] = node_head_z[n] = head.z;
                    }
                }
                // Up, its highest node stands 0.3 m over the highest of it
                // down: a pantograph's head rises 0.55 (the ЭП2К's knee, its
                // head node misplaced in the shape) to 1.35 m (the ЭД4М's);
                // the ВЛ80С's switch stays inside the body and drops.
                for (std::size_t n = 0; n < simulation::pantograph_count; ++n)
                    if (top_up[n] > -1e8f && top_up[n] - top_down[n] >= 0.3f) car.pantograph_wire |= static_cast<std::uint8_t>(1u << n);
                // The head's place along the car from the pantograph's own
                // geometry up: its highest points (within 5 cm of the top),
                // their middle. Its highest node can be a joint (testers
                // 2026-12-01: the ЭП1М's front arc at its knee, under the
                // wire's height there).
                std::array<float, simulation::pantograph_count> top_y, z_sum{};
                std::array<int, simulation::pantograph_count> z_count{};
                top_y.fill(-1e9f);
                const auto number_of = [&](std::size_t m) -> int {
                    for (std::size_t guard = 0; m < rig.parents.size() && guard <= rig.parents.size(); ++guard) {
                        for (const auto& [matrix, number] : car.pantograph_nodes)
                            if (static_cast<std::size_t>(matrix) == m) return number;
                        const auto parent = rig.parents[m];
                        if (parent < 0) break;
                        m = static_cast<std::size_t>(parent);
                    }
                    return 0;
                };
                std::vector<std::pair<int, glm::vec3>> points;
                std::vector<int> numbers(rig.nodes.size(), -1);
                for (const auto& draw : rig.draws) {
                    if (draw.level != 0 || draw.node < 0 || static_cast<std::size_t>(draw.node) >= numbers.size()) continue;
                    auto& number = numbers[static_cast<std::size_t>(draw.node)];
                    if (number < 0) number = number_of(static_cast<std::size_t>(draw.node));
                    if (number <= 0 || number > static_cast<int>(simulation::pantograph_count)) continue;
                    for (std::uint32_t k = draw.first_index; k < draw.first_index + draw.index_count && k < rig.indices.size(); ++k) {
                        const auto index = rig.indices[k];
                        if (index >= rig.vertices.size()) continue;
                        const auto& v = rig.vertices[index].position;
                        const auto at = point(up, static_cast<std::size_t>(draw.node), glm::vec3{v[0], v[1], v[2]});
                        points.emplace_back(number, at);
                        top_y[static_cast<std::size_t>(number - 1)] = (std::max)(top_y[static_cast<std::size_t>(number - 1)], at.y);
                    }
                }
                for (const auto& [number, at] : points) {
                    const auto n = static_cast<std::size_t>(number - 1);
                    if (at.y < top_y[n] - 0.05f) continue;
                    z_sum[n] += at.z;
                    ++z_count[n];
                }
                for (std::size_t n = 0; n < simulation::pantograph_count; ++n)
                    if (z_count[n] > 0) car.pantograph_head_z[n] = z_sum[n] / static_cast<float>(z_count[n]);
            } else {
                car.pantograph_wire = 0xFF;
            }
            if (static const bool probe = std::getenv("OPENRTS_PANTO_PROBE") != nullptr; probe) {
                std::cout << "panto heads " << car.shape.str() << ": reach the wire 0x" << std::hex << int(car.pantograph_wire) << std::dec;
                for (std::size_t n = 0; n < simulation::pantograph_count; ++n)
                    std::cout << " z" << (n + 1) << " " << car.pantograph_head_z[n] << " (its highest node " << node_head_z[n] << ")";
                std::cout << std::endl;
            }
        }
        if (const auto bytes = vfs_->read(formats::shape_description(*vfs_, car.shape))) {
            const auto details = formats::parse_exterior_details(*bytes);
            if (details.walkable() || details.door_ways()) car.outside = std::make_shared<const formats::ExteriorDetails>(details);
            // A node's own key frames: the ED9M's doors move over frames
            // 0..5 of a 250-frame shape animation.
            const auto node_last_frame = [&](const std::size_t m) {
                float last = 0.0f;
                for (const auto& animation : rig.animations) {
                    for (const auto& node : animation.nodes) {
                        if (node.matrix_index != static_cast<std::int32_t>(m)) continue;
                        for (const auto& key : node.positions) last = (std::max)(last, static_cast<float>(key.frame));
                        for (const auto& key : node.rotations) last = (std::max)(last, static_cast<float>(key.frame));
                    }
                }
                return last;
            };
            // Wheel chocks (WagonObjects DragA / DragB): which end each node
            // is at by its place in the shape, z > 0 the front.
            const auto node_z = [&](std::size_t m) {
                float z = 0.0f;
                for (std::size_t guard = 0; m < rig.nodes.size() && guard <= rig.nodes.size(); ++guard) {
                    z += rig.nodes[m].values[11];
                    const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                    if (parent < 0) break;
                    m = static_cast<std::size_t>(parent);
                }
                return z;
            };
            const auto under = [&](std::size_t m, const std::size_t top) {
                for (std::size_t guard = 0; m < rig.nodes.size() && guard <= rig.nodes.size(); ++guard) {
                    if (m == top) return true;
                    const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                    if (parent < 0) return false;
                    m = static_cast<std::size_t>(parent);
                }
                return false;
            };
            for (const auto& object : details.wagon_objects) {
                if ((object.kind != "draga" && object.kind != "dragb") || !object.first_state_invisible) continue;
                if (!object.shape.empty() && object.nodes.empty()) {
                    // A shape of its own: the car's folder, else GLOBAL\SHAPES
                    // (DRAG.s, UZDdrag.s), else TRAINS\OBJECTS.
                    core::VirtualPath found;
                    for (const std::string base : {"TRAINS/TRAINSET/" + car.folder + "/", std::string("GLOBAL/SHAPES/"), std::string("TRAINS/OBJECTS/")}) {
                        if (auto path = core::VirtualPath::parse(base + object.shape); path && assets::exists(*vfs_, *path)) {
                            found = *path;
                            break;
                        }
                    }
                    if (found.str().empty()) continue;
                    const auto& p = object.position;
                    const auto& d = object.direction;
                    glm::mat4 placement = glm::translate(glm::mat4{1.0f}, glm::vec3{p[0], p[1], p[2]});
                    placement = glm::rotate(placement, glm::radians(d[1]), glm::vec3{0.0f, 1.0f, 0.0f});
                    placement = glm::rotate(placement, glm::radians(d[0]), glm::vec3{1.0f, 0.0f, 0.0f});
                    placement = glm::rotate(placement, glm::radians(d[2]), glm::vec3{0.0f, 0.0f, 1.0f});
                    const bool shape_front = p[2] != 0.0f ? p[2] > 0.0f : object.kind == "draga";
                    car.chock_shapes.push_back({car.freight_shapes.size(), placement, shape_front});
                    car.freight_shapes.push_back(found);
                    car.freight_requested = false;
                    continue;
                }
                for (const auto& name : object.nodes) {
                    for (std::size_t m = 0; m < rig.nodes.size(); ++m) {
                        if (lower(rig.nodes[m].name) != lower(name)) continue;
                        const float z = node_z(m);
                        const bool shape_front = z != 0.0f ? z > 0.0f : object.kind == "draga";
                        for (std::size_t c = 0; c < rig.nodes.size(); ++c) {
                            if (under(c, m)) car.chock_nodes.push_back({static_cast<std::int32_t>(c), shape_front});
                        }
                        break;
                    }
                }
            }
            // The hoses, end cocks, cables, handbrake and coupler lock
            // (docs/animation.md). The end by the name: A the shape's front
            // (+z), as the cars of the test install have them (their DragA,
            // EndValveA, BrakePipeA all at +z; the ВЛ82м's ryk.s parts sit
            // at z 0 and only the name tells).
            {
                using Kind = Car::StatePart::Kind;
                const auto kind_of = [](const std::string& kind) -> std::optional<std::pair<Kind, char>> {
                    static constexpr std::pair<std::string_view, Kind> names[] = {
                        {"brakepipe", Kind::brake_pipe}, {"chargingpipe", Kind::charging_pipe}, {"endvalve", Kind::end_valve},
                        {"epbrake", Kind::ep_cable},     {"smecable", Kind::sme_cable},         {"hvcable", Kind::hv_cable},
                        {"couplinglock", Kind::coupling_lock}};
                    if (kind == "handbrake") return std::pair{Kind::handbrake, 'a'};
                    for (const auto& [name, k] : names) {
                        if (kind.size() == name.size() + 1 && kind.starts_with(name) && (kind.back() == 'a' || kind.back() == 'b'))
                            return std::pair{k, kind.back()};
                    }
                    return std::nullopt;
                };
                std::shared_ptr<const formats::ExteriorDetails> kept;
                for (std::size_t k = 0; k < details.wagon_objects.size(); ++k) {
                    const auto& object = details.wagon_objects[k];
                    const auto kind = kind_of(object.kind);
                    if (!kind) continue;
                    if (!kept) kept = std::make_shared<const formats::ExteriorDetails>(details);
                    Car::StatePart part{.kind = kind->first, .shape_front = kind->second == 'a', .object = &kept->wagon_objects[k]};
                    if (!object.shape.empty()) {
                        // A shape of its own (DISK.s, the ВЛ82м's ryk.s): as
                        // the chocks', its ChildNodes in it.
                        core::VirtualPath found;
                        for (const std::string base : {"TRAINS/TRAINSET/" + car.folder + "/", std::string("GLOBAL/SHAPES/"), std::string("TRAINS/OBJECTS/")}) {
                            if (auto path = core::VirtualPath::parse(base + object.shape); path && assets::exists(*vfs_, *path)) {
                                found = *path;
                                break;
                            }
                        }
                        if (found.str().empty()) continue;
                        const auto& p = object.position;
                        const auto& d = object.direction;
                        part.placement = glm::translate(glm::mat4{1.0f}, glm::vec3{p[0], p[1], p[2]});
                        part.placement = glm::rotate(part.placement, glm::radians(d[1]), glm::vec3{0.0f, 1.0f, 0.0f});
                        part.placement = glm::rotate(part.placement, glm::radians(d[0]), glm::vec3{1.0f, 0.0f, 0.0f});
                        part.placement = glm::rotate(part.placement, glm::radians(d[2]), glm::vec3{0.0f, 0.0f, 1.0f});
                        part.shape = car.freight_shapes.size();
                        car.freight_shapes.push_back(found);
                        car.freight_requested = false;
                    } else {
                        for (const auto& name : object.nodes) {
                            for (std::size_t m = 0; m < rig.nodes.size(); ++m) {
                                if (lower(rig.nodes[m].name) != lower(name)) continue;
                                for (std::size_t c = 0; c < rig.nodes.size(); ++c) {
                                    if (!under(c, m)) continue;
                                    part.nodes.push_back(static_cast<std::int32_t>(c));
                                    part.last_frame = (std::max)(part.last_frame, node_last_frame(c));
                                }
                                break;
                            }
                        }
                        if (part.nodes.empty()) continue;
                        part.found = true;
                    }
                    car.state_parts.push_back(std::move(part));
                }
                if (!car.state_parts.empty()) car.details = std::move(kept);
            }
            for (const auto& name : details.interior_parts) {
                for (std::size_t m = 0; m < rig.nodes.size(); ++m) {
                    if (lower(rig.nodes[m].name) != lower(name)) continue;
                    for (std::size_t c = 0; c < rig.nodes.size(); ++c)
                        if (under(c, m)) car.interior_part_nodes.push_back(static_cast<std::int32_t>(c));
                    break;
                }
            }
            auto& doors = doors_of(car);
            doors.doors.clear();
            doors.groups.clear();
            car.door_nodes.clear();
            for (std::size_t k = 0; k < details.door_details.size(); ++k) {
                const auto& door = details.door_details[k];
                doors.groups.push_back(door.global_id);
                for (std::size_t m = 0; m < rig.nodes.size(); ++m) {
                    if (lower(rig.nodes[m].name) != lower(door.name)) continue;
                    doors.doors.push_back({.name = door.name,
                                           .index = k,
                                           .group = door.global_id,
                                           .time = (std::max)(door.anim_time, 0.05f)});
                    car.door_nodes.push_back({.node = static_cast<std::int32_t>(m), .last_frame = node_last_frame(m)});
                    break;
                }
            }
            add_end_cables(car, rig, node_last_frame, details);
        }
        car.still_nodes.clear();
        if (!rig.animations.empty()) {
            const auto driven = [&](const std::int32_t m) {
                const auto in = [m](const auto& list, const auto& node_of) {
                    return std::any_of(list.begin(), list.end(), [&](const auto& item) { return node_of(item) == m; });
                };
                const auto self = [](const std::int32_t n) { return n; };
                const auto first = [](const auto& pair) { return pair.first; };
                if (in(car.wheels, self) || in(car.bogies, first) || in(car.pantograph_nodes, first) || in(car.chock_nodes, first)) return true;
                if (in(car.door_nodes, [](const Car::DoorNode& d) { return d.node; })) return true;
                return std::any_of(car.state_parts.begin(), car.state_parts.end(), [&](const Car::StatePart& part) {
                    return !part.shape && std::find(part.nodes.begin(), part.nodes.end(), m) != part.nodes.end();
                });
            };
            for (const auto& node : rig.animations.front().nodes) {
                const auto m = node.matrix_index;
                if (m < 0 || static_cast<std::size_t>(m) >= rig.nodes.size() || (node.positions.empty() && node.rotations.empty())) continue;
                if (driven(m)) continue;
                const auto at_zero = assets::animate_node(rig, 0, static_cast<std::size_t>(m), 0.0f);
                const auto& rest = rig.nodes[static_cast<std::size_t>(m)].values;
                bool off = false;
                for (int v = 0; v < 12; ++v) off = off || std::abs(at_zero.values[v] - rest[v]) > 1e-3f;
                if (off) car.still_nodes.push_back(m);
            }
        }
        if (!lowest_axle) lowest_axle = lowest_any;
        // WheelRadius, unless the drawn wheel's tread (that WHEELS node's,
        // the nearest level) is off it by over 1.5 cm: then the drawn one,
        // which is what shows on the rails (formats::rail_radius). Too large
        // a WheelRadius lifted cars above the rails (the Д1-770's 0.615 m
        // against its drawn 0.475 m, testers 2026-11-30; the ТЭП70БС's
        // 0.725, the 750 mm gauge cars' 0.5); too small a one sank them in
        // (the ЭР9М's motor cars: 0.425 m against a 0.487 m tread, testers
        // 2026-12-03). The tread leaves out the flange and planes with a
        // wheel's picture (the ВЛ80С's 0.688 m half height).
        float radius = car.definition->wheel_radius;
        if (const auto wheel = axle_node < rig.nodes.size() ? model->wheel(axle_node) : std::nullopt) {
            if (const auto on_rails = formats::rail_radius(*wheel, radius); on_rails.drawn) {
                std::cout << trf("train: car %zu %s: WheelRadius %g m, the drawn wheel's %g m: the drawn one puts it on the rails", i + 1,
                                 car.definition->name.c_str(), static_cast<double>(radius), static_cast<double>(on_rails.radius))
                          << std::endl;
                radius = on_rails.radius;
            }
        }
        if (lowest_axle && radius > 0.05f) {
            // The tread (axle height - the wheel's radius) on the rail head.
            const float wanted = rail_top - (*lowest_axle - radius);
            car.lift = std::clamp(wanted, 0.1f, 0.5f);
            // Out of the range a car rides in (a WheelRadius given as the
            // diameter, axles far off the shape's origin): said in the log,
            // as a car riding above the rails or in them shows (testers
            // 2026-11-30, a Д1 "flying").
            if (wanted != car.lift) {
                std::cout << trf("train: car %zu %s: lift %g m, held from %g m (axles at %g m, wheel radius %g m)", i + 1,
                                 car.definition->name.c_str(), static_cast<double>(car.lift), static_cast<double>(wanted),
                                 static_cast<double>(*lowest_axle), static_cast<double>(radius))
                          << std::endl;
            }
            if (lowest_any && *lowest_any + 0.01f < *lowest_axle) {
                const float all = std::clamp(rail_top - (*lowest_any - radius), 0.1f, 0.5f);
                std::cout << trf("train: car %zu %s: lift %g m by the first WHEELS node of each name (%g m; every one's lowest, %g m, "
                                 "would lift it %g m)",
                                 i + 1, car.definition->name.c_str(), static_cast<double>(car.lift), static_cast<double>(*lowest_axle),
                                 static_cast<double>(*lowest_any), static_cast<double>(all))
                          << std::endl;
            }
        } else {
            std::cout << (lowest_axle ? trf("train: car %zu %s: lift %g m by default (no WheelRadius)", i + 1, car.definition->name.c_str(),
                                            static_cast<double>(car.lift))
                                      : trf("train: car %zu %s: lift %g m by default (no WHEELS nodes in its shape)", i + 1,
                                            car.definition->name.c_str(), static_cast<double>(car.lift)))
                      << std::endl;
        }
        if (bogies >= 2 && front_z > rear_z) {
            // Distances along the train: a flipped car has its shape front towards the rear.
            if (car.flipped) {
                unit.train->set_bogies(i, -rear_z, front_z);
            } else {
                unit.train->set_bogies(i, front_z, -rear_z);
            }
        }
    }
    }
}

void TrainView::apply_handles(const SceneInput& input) {
    using Handle = simulation::DriverHandles::BrakeHandle;
    if (!driver_ || units_.empty()) return;
    if (!guest_mode_ && units_.front().role != Role::driven) return;
    auto& d = *driver_;
    // Position I is held: the handle springs back to II when [ is let go.
    if (d.brake == Handle::charge && !input.brake_less_held) d.brake = Handle::running;
    if (!any_handle(input)) return;
    if (input.throttle_up && d.throttle < d.notches) ++d.throttle;
    if (input.throttle_down && d.throttle > 0) --d.throttle;
    // The reverser is kept towards the train front; the driver's "forward"
    // is his cab's (a cab facing the train rear: the other way).
    int forward = 1;
    if (guest_mode_ && !guest_keys_.empty()) {
        // A pusher's own locomotive faces the way its crew does: its
        // "forward" is towards the train rear when the car is turned.
        const auto& cars = units_.front().cars;
        for (const auto key : guest_keys_) {
            const auto car = std::find_if(cars.begin(), cars.end(), [&](const auto& c) { return c.key == key; });
            if (car == cars.end()) continue;
            if (car->flipped) forward = -1;
            break;
        }
    } else if (cab_car_ < units_.front().cars.size() && cab_car_ < driven().cars().size()) {
        const bool turned = cab_ && cab_->turned();
        if (driven().cars()[cab_car_].flipped != turned) forward = -1;
    }
    if (input.reverser_forward && d.reverser * forward < 1) d.reverser += forward;
    if (input.reverser_back && d.reverser * forward > -1) d.reverser -= forward;
    if (input.brake_more && d.brake != Handle::emergency) d.brake = static_cast<Handle>(static_cast<int>(d.brake) + 1);
    if (input.brake_less && d.brake != Handle::charge) d.brake = static_cast<Handle>(static_cast<int>(d.brake) - 1);
    if (input.independent_more) d.independent = (std::min)(d.independent + 0.5f, 4.0f);
    if (input.independent_less) d.independent = (std::max)(d.independent - 0.5f, 0.0f);
    if (input.toggle_ep) d.ep_brake = !d.ep_brake;
}

TrainView::DrivenKeys TrainView::driven_keys() const {
    DrivenKeys keys;
    if (units_.empty() || units_.front().role != Role::driven) return keys;
    const auto& cars = units_.front().cars;
    if (cab_car_ < cars.size()) keys.cab = cars[cab_car_].key;
    if (engineer_car_ < cars.size()) keys.engineer = cars[engineer_car_].key;
    return keys;
}

void TrainView::reattach_driver(const DrivenKeys* keep) {
    if (!loaded()) return;
    if (units_.front().role != Role::driven) {
        attach_role(units_.front());
        return;
    }
    auto& train = driven();
    // The engine driven from stays master when it is still in the train.
    std::size_t master = SIZE_MAX;
    if (keep && keep->cab) {
        const auto& cars = units_.front().cars;
        for (std::size_t i = 0; i < cars.size(); ++i)
            if (cars[i].key == keep->cab) master = i;
    }
    for (std::size_t i = 0; i < train.cars().size(); ++i) train.set_module(i, nullptr);
    const auto old = driver_ ? std::optional<simulation::DriverHandles>{*driver_} : std::nullopt;
    driver_ = simulation::attach_keyboard_driver(train, master);
    if (driver_ && old) {
        const auto notches = driver_->notches;
        *driver_ = *old;
        driver_->notches = notches;
        driver_->throttle = (std::min)(driver_->throttle, notches);
    }
    // A guest's group keeps its own handles when the host changes cab or the
    // consist is rebound: the host's attach above put its driver on every car.
    if (!guest_mode_ && guest_driver_ && !guest_keys_.empty()) {
        std::vector<std::size_t> indices;
        const auto& cars = units_.front().cars;
        for (const auto key : guest_keys_) {
            for (std::size_t i = 0; i < cars.size(); ++i)
                if (cars[i].key == key) {
                    indices.push_back(i);
                    break;
                }
        }
        const auto guest_old = std::optional<simulation::DriverHandles>{*guest_driver_};
        if (auto group = simulation::attach_keyboard_group(train, indices)) {
            const auto notches = group->notches;
            *group = *guest_old;
            group->notches = notches;
            group->throttle = (std::min)(group->throttle, notches);
            guest_driver_ = std::move(group);
        }
    }
    if (keep && keep_attached(*keep)) return;
    attach_legacy();
}

// Cars coupled on or cut off while the player drives: RTS rebinds nothing
// (a DLL is bound to its car once, 0x5026FC) and regroups (0x4F995C); the
// engineer stays where he is. False: start again (attach_legacy).
bool TrainView::keep_attached(const DrivenKeys& keep) {
    auto& unit = units_.front();
    const auto find = [&](const std::uint32_t key) {
        for (std::size_t i = 0; i < unit.cars.size() && key; ++i)
            if (unit.cars[i].key == key) return i;
        return SIZE_MAX;
    };
    const auto cab = find(keep.cab);
    if (cab == SIZE_MAX || !cab_) return false;
    if (legacy_) {
        unit.host = true;
        if (!reconsist_host()) {
            std::cerr << tr("locomotive DLLs: the consist changed, starting them again") << std::endl;
            return false;
        }
        // The cab's car is the player's engine (or one without a DLL).
        if (legacy_->has_dll(cab) && legacy_->player() != cab) return false;
    }
    cab_car_ = cab;
    const auto engineer = find(keep.engineer);
    if (engineer == SIZE_MAX) {
        // He was in a car that left: back to the driver's seat.
        const bool inside = engineer_.inside();
        visit_cab_.reset();
        engineer_car_ = cab_car_;
        if (inside) set_engineer(true);
    } else {
        engineer_car_ = engineer;
        if (engineer_car_ == cab_car_) visit_cab_.reset();
    }
    attach_native();
    if (legacy_) std::cerr << trf("locomotive DLLs: kept through the change, the player is in car %zu", legacy_->player() + 1) << std::endl;
    return true;
}

// The Train window's DLL brake choices, as last remembered, and "without
// Brakes.dll" for the trains made from now on (docs/brakes-dll-replacement.md
// "The rest", 7). Before the train's DLLs too: the first train of a run is
// made before the first update (until 2026-11-21 it always had Brakes.dll
// loaded, the box ticked or not: the testers' ВЛ10У).
void TrainView::load_brake_choices() {
    if (!dll_air_loaded_) {
        dll_air_loaded_ = true;
        dll_air_ = std::clamp(std::atoi(remembered("dll_air").value_or("2").c_str()), 0, 2);
    }
    if (!own_brakes_loaded_) {
        own_brakes_loaded_ = true;
        // The settings' one-time changes first (the books' numbers after
        // v0.58.0), as the start menu does: a run without it too.
        (void)load_brake_settings();
        own_brakes_ = std::clamp(std::atoi(remembered("own_brakes").value_or("1").c_str()), 0, 1);
        brake_numbers_ = std::clamp(std::atoi(remembered("brake_numbers").value_or("1").c_str()), 0, 1);
        own_klub_ = std::clamp(std::atoi(remembered("own_klub").value_or("1").c_str()), 0, 1);
        klub_map_ = remembered("klub_map").value_or("1") != "0";
        klub_objects_ = remembered("klub_objects").value_or("0") == "1";
        simulation::ek_switch_limits() = remembered("ek_switches").value_or("0") == "1";
        simulation::overcharge_removal_seconds() =
            static_cast<float>(std::clamp(std::atoi(remembered("overcharge_removal").value_or("100").c_str()), 50, 200));
        no_brakes_dll_ = remembered("no_brakes_dll").value_or("1") == "1";
        freight_auto_mode_ = remembered("freight_auto_mode").value_or("1") == "1";
        physical_air_ = physical_air_run_ || remembered("physical_air").value_or("0") == "1";
        dll_64_ = remembered("dll_64").value_or("0") == "1";
        own_savpe_ = std::clamp(std::atoi(remembered("own_savpe").value_or("1").c_str()), 0, 1);
        own_couplers_ = std::clamp(std::atoi(remembered("own_couplers").value_or("0").c_str()), 0, 1);
        passenger_gear_ = std::clamp(std::atoi(remembered("passenger_gear").value_or("0").c_str()), 0, 2);
    }
    trainplugin::LegacyConsist::set_prefer_64bit_dlls(dll_64_);
    trainplugin::LegacyConsist::set_own_savpe(own_savpe_ == 1);
    trainplugin::LegacyConsist::set_without_brakes_dll(no_brakes_dll_ && realistic_air_ && dll_air_ != 0 && own_klub_ == 1 && own_brakes_ == 1);
}

void TrainView::attach_legacy() {
    legacy_.reset();
    legacy_status_.clear();
    if (units_.empty() || units_.front().role != Role::driven) return;
    load_brake_choices();
    auto& unit = units_.front();
    std::vector<LegacyCarRef> cars;
    for (const auto& car : unit.cars) cars.push_back({car.definition, car.folder, car.uid, car.key});
    // A train put down cold, on or running starts so (Track control);
    // cold, its pantographs stay down.
    const int start = unit.start_state.value_or(start_state_);
    if (unit.start_state) pantographs_down_ = *unit.start_state == 0;
    // A train just made and started cold: its main reservoirs empty (a DLL's
    // Init may fill them; testers, 2026-11-16: the cold ЭД4М had 8.5 atm).
    if (fresh_train_ && start == 0) {
        auto& train = *unit.train;
        for (std::size_t i = 0; i < train.cars().size(); ++i) {
            const auto& c = train.cars()[i];
            train.set_air(i, {.pipe = c.pipe, .charging_pipe = c.charging_pipe, .cylinder = c.cylinder, .auxiliary = c.auxiliary,
                              .control = c.control, .main_reservoir = 0.0f});
        }
    }
    legacy_ = LegacyCab::attach(*vfs_, cars, *unit.train, legacy_status_, start, &route_, std::exchange(fresh_train_, false));
    // A new host: the driven train alone (the parts cut off before went with
    // the old one; their controllers turn inert).
    for (auto& each : units_) {
        each.host = false;
        each.host_train = SIZE_MAX;
    }
    host_keys_.clear();
    if (legacy_) {
        unit.host = true;
        unit.host_train = 0;
        host_keys_.emplace_back();
        for (const auto& car : unit.cars) host_keys_.back().push_back(car.key);
        // The player's other trains (the network's own) join the new host, to
        // be bound when he gets in and to go on when he leaves.
        bool more = false;
        for (std::size_t u = 1; u < units_.size(); ++u) {
            if (units_[u].remote || !(boardable_.contains(units_[u].train->id()) || units_[u].live)) continue;
            units_[u].host = true;
            more = true;
        }
        if (more && !reconsist_host()) std::cerr << tr("locomotive DLLs: the player's other trains not taken in") << std::endl;
    }
    attach_cab(legacy_ ? legacy_->player() : SIZE_MAX);
    if (!legacy_status_.empty()) {
        message_ = tr("locomotive DLLs: ") + legacy_status_;
        std::cerr << tr("locomotive DLLs: ") << legacy_status_ << std::endl;
    }
    if (legacy_) std::fprintf(stderr, "%s\n", trf("locomotive DLLs: running, the player is in car %zu", legacy_->player() + 1).c_str());
#ifdef _WIN32
    // Without MVer = 1 (core/installation.hpp) some trains' DLLs cut
    // traction: said on the screen once a game, the first DLL train taken
    // (the log has it from the start; testers 2026-12-21 read neither).
    if (static bool told = false; legacy_ && !told && core::registry_mver() != true) {
        told = true;
        show_note(tr("Windows's registry has no MVer = 1 in RTS's key (or no such key at all, where RTS was never installed): some trains' DLLs then cut traction, keep the main breaker off or stop the diesel. That is their content's own check, and openRTS does not change it: start the game once from the launcher of the build those trains came with."), 20.0);
    }
#endif
    // openRTS's САВПЭ chosen, the installed Usavp.dll kept: it also runs
    // the train's other devices, an ИТП or a roller route board
    // (LegacyConsist::savpe_runs_other_devices); openRTS's САВПЭ works
    // beside it.
    if (legacy_ && legacy_->savpe_beside())
        std::cerr << tr("САВПЭ: the train's Usavp.dll also runs its ИТП or route board: kept, openRTS's САВПЭ works beside it") << std::endl;
    // openRTS's САВПЭ chosen, a Usavp.dll in the train but no САВПЭ in its
    // cabs (LegacyConsist::has_savpe): the Usavp.dll runs as installed,
    // openRTS's САВПЭ is off (testers 2026-12-24).
    if (legacy_ && legacy_->driver() && own_savpe_ == 1) {
        bool usavp = false, fitted = false;
        for (const auto& car : unit.cars)
            if (car.definition && car.definition->engine)
                for (const auto& library : car.definition->engine->aux_libraries) {
                    usavp = usavp || trainplugin::LegacyConsist::is_savpe_module(library.module);
                    fitted = fitted || trainplugin::LegacyConsist::is_savpe_library(library);
                }
        if (usavp && !fitted) std::cerr << tr("САВПЭ: the train has none (no «Сеть» nor screen of it in its cabs): its Usavp.dll runs as installed, openRTS's САВПЭ says nothing") << std::endl;
    }
    attach_native();
}

void TrainView::attach_cab(std::size_t player) {
    auto& unit = units_.front();
    // The 3-D cab of the engine the player drives: the DLL's one, else the first engine.
    engineer_.off();
    visit_cab_.reset();
    cab_.reset();
    cab_car_ = SIZE_MAX;
    engineer_car_ = SIZE_MAX;
    cab_requested_ = false;
    // A native plugin's engine next (EngExtended ORTSTrainPlugin), else the first engine.
    for (std::size_t i = 0; player == SIZE_MAX && i < unit.cars.size(); ++i)
        if (unit.cars[i].definition && unit.cars[i].definition->engine && !unit.cars[i].definition->engine->train_plugin.empty()) player = i;
    for (std::size_t i = 0; player == SIZE_MAX && i < unit.cars.size(); ++i)
        if (unit.cars[i].definition && unit.cars[i].definition->engine) player = i;
    if (player < unit.cars.size()) {
        const auto& car = unit.cars[player];
        cab_ = make_cab(car);
        if (cab_) cab_car_ = player;
    }
}

bool TrainView::reconsist_host() {
    if (!legacy_ || units_.empty()) return false;
    std::vector<std::vector<LegacyCarRef>> trains;
    std::vector<simulation::Train*> sims;
    std::vector<std::size_t> which;
    std::vector<std::uint32_t> types;
    std::vector<std::int16_t> starts;
    units_.front().host = true;
    for (std::size_t u = 0; u < units_.size(); ++u) {
        auto& unit = units_[u];
        unit.host_train = SIZE_MAX;
        if (!unit.host) continue;
        // Another client's now (a train taken away, the network): its DLLs
        // stay bound and keep their state, but do not run (RTS kind 2).
        types.push_back(unit.remote ? 2u : u == 0 ? 1u : 3u);
        // Engines bound now start as the train was put down (cold, on), else running.
        starts.push_back(u == 0 ? std::int16_t{-1} : unit.start_state ? static_cast<std::int16_t>(*unit.start_state) : std::int16_t{2});
        trains.emplace_back();
        for (const auto& car : unit.cars) trains.back().push_back({car.definition, car.folder, car.uid, car.key});
        sims.push_back(unit.train.get());
        which.push_back(u);
    }
    legacy_->set_train_types(std::move(types));
    legacy_->set_train_starts(std::move(starts));
    if (!legacy_->reconsist(*vfs_, trains, sims)) return false;
    host_keys_.clear();
    for (std::size_t t = 0; t < which.size(); ++t) {
        auto& unit = units_[which[t]];
        unit.host_train = t;
        host_keys_.emplace_back();
        for (const auto& car : unit.cars) host_keys_.back().push_back(car.key);
        // A part cut off moves by its own DLLs (RTS runs them, 0x424488);
        // one sent off with a path keeps its driver.
        if (t == 0 || unit.role != Role::standing || unit.remote) continue;
        for (std::size_t i = 0; i < unit.cars.size(); ++i)
            if (legacy_->has_dll(t, i)) unit.train->set_module(i, legacy_->controller(t, i));
    }
    return true;
}

bool TrainView::host_current() const {
    if (!legacy_) return true;
    std::size_t t = 0;
    for (const auto& unit : units_) {
        if (!unit.host) continue;
        if (t >= host_keys_.size() || unit.host_train != t || unit.cars.size() != host_keys_[t].size()) return false;
        for (std::size_t i = 0; i < unit.cars.size(); ++i)
            if (unit.cars[i].key != host_keys_[t][i]) return false;
        ++t;
    }
    return t == host_keys_.size() && t == legacy_->trains();
}

const dllhost::CarOutput* TrainView::dll_output(const std::size_t u, const std::size_t i) const {
    if (!legacy_ || u >= units_.size() || units_[u].host_train == SIZE_MAX) return nullptr;
    return legacy_->output(units_[u].host_train, i);
}

bool TrainView::dll_car(const std::size_t u, const std::size_t i) const {
    return legacy_ && u < units_.size() && units_[u].host_train != SIZE_MAX && legacy_->has_dll(units_[u].host_train, i);
}

void TrainView::take_sound_variables() {
    // Each car's SMS variables as its DLL left them this step, into its
    // sounds (step 5 part 4: data); none where no DLL steps it here. A remote
    // train's come from its owner (set_remote_sound): not these (one given
    // away keeps its DLLs, stopped: their last variables held its sound over
    // the owner's, 2026-11-29).
    const auto* driver = legacy_ ? legacy_->driver() : nullptr;
    for (auto& unit : units_) {
        if (unit.remote) continue;
        const auto t = unit.host_train;
        for (std::size_t i = 0; i < unit.cars.size(); ++i) {
            auto& sounds = sounds_of(unit.cars[i]);
            const auto* out = driver && t != SIZE_MAX ? driver->consist().output(t, i) : nullptr;
            if (!out || !out->has_engine) {
                sounds.vars.reset();
                sounds.cab_vars.reset();
            } else {
                sounds.vars = out->sms_ext;
                // The cab's: the player's train's (RTSCabinSound).
                if (t == 0) sounds.cab_vars = out->sms_cab; else sounds.cab_vars.reset();
            }
            sounds.aux_vars.clear();
            if (out)
                for (const auto& aux : out->aux_sound) sounds.aux_vars.push_back(aux.vars);
        }
    }
}

bool TrainView::take_over_host_unit() {
    if (!legacy_ || units_.empty() || !units_.front().host) return false;
    auto& unit = units_.front();
    // The player's engine there: the first with a DLL and a driving cab (a
    // part cut off from a multiple unit may start with a motor car, whose
    // Cabin is its salon), else the first with a DLL.
    std::size_t player = SIZE_MAX, first = SIZE_MAX;
    for (std::size_t i = 0; i < unit.cars.size() && player == SIZE_MAX; ++i) {
        if (!legacy_->has_dll(unit.host_train, i)) continue;
        if (first == SIZE_MAX) first = i;
        const auto& engine = *unit.cars[i].definition->engine;
        if (engine.cab_view && !engine.cabin.empty()) player = i;
    }
    if (player == SIZE_MAX) player = first;
    if (player == SIZE_MAX) return false;
    auto& train = *unit.train;
    for (std::size_t i = 0; i < train.cars().size(); ++i) train.set_module(i, nullptr);
    driver_ = simulation::attach_keyboard_driver(train, player);
    if (!reconsist_host()) return false;
    if (legacy_->player() != player && !legacy_->enter(player, train, unit.start_state.value_or(-1))) return false;
    attach_cab(legacy_->player());
    std::fprintf(stderr, "%s\n", trf("locomotive DLLs: the player takes car %zu of a train they had left", legacy_->player() + 1).c_str());
    attach_native();
    return true;
}

// A native openRTS plugin (include/openrts/plugin/train_plugin.h) on the
// driven engine: it gets the engine's controller, its cab (.sd) and keys.
void TrainView::attach_native() {
    native_car_ = SIZE_MAX;
    native_bindings_.clear();
    native_going_down_.clear();
    if (units_.empty() || units_.front().role != Role::driven || cab_car_ >= units_.front().cars.size()) {
        native_.reset();
        return;
    }
    auto& unit = units_.front();
    const auto& car = unit.cars[cab_car_];
    const auto* engine = car.definition && car.definition->engine ? &*car.definition->engine : nullptr;
    if (!engine || engine->train_plugin.empty() || (legacy_ && legacy_->has_dll(cab_car_))) {
        native_.reset();
        return;
    }
    // The same engine as before (a coupling, a cut): the plugin keeps its state.
    if (!native_ || native_->definition() != car.definition) {
        native_.reset();
        const auto file = formats::wagon_path(car.folder, car.definition->name, true);
        const auto dll = file.parent().resolve(engine->train_plugin);
        std::string error;
        std::unique_ptr<trainplugin::NativeLocomotive> loaded;
        if (dll && trainplugin::NativeLocomotive::is_script(engine->train_plugin)) {
            // A Luau plugin (docs/mods-api.md §7): read through the VFS.
            loaded = trainplugin::NativeLocomotive::load_script(vfs_, *dll, *car.definition, cab_ ? &cab_->description() : nullptr, &error);
        } else {
            const auto real = dll ? vfs_->real_path(*dll, std::filesystem::temp_directory_path() / "openrts", &error) : std::nullopt;
            if (!real) {
                message_ = trf("native plugin %s: not found", engine->train_plugin.c_str());
                std::fprintf(stderr, "%s\n", trf("native plugin %s: not found %s", engine->train_plugin.c_str(), error.c_str()).c_str());
                return;
            }
            if (trainplugin::NativeLocomotive::is_wasm(engine->train_plugin))
                loaded = trainplugin::NativeLocomotive::load_wasm(*real, *car.definition, cab_ ? &cab_->description() : nullptr, &error);
            else
                loaded = trainplugin::NativeLocomotive::load(*real, *car.definition, cab_ ? &cab_->description() : nullptr, &error);
        }
        if (!loaded) {
            message_ = trf("native plugin: %s", error.substr(0, error.find('\n')).c_str());
            std::fprintf(stderr, "%s\n", trf("native plugin: %s", error.c_str()).c_str());
            return;
        }
        native_ = std::move(loaded);
        std::fprintf(stderr, "%s\n", trf("native plugin: %s on car %zu", native_->plugin_name().c_str(), cab_car_ + 1).c_str());
    }
    native_car_ = cab_car_;
    // The train's controller forwards to the plugin the viewer keeps.
    struct Forward final : simulation::CarModule {
        [[nodiscard]] std::string_view name() const override { return "plugin"; }
        std::shared_ptr<trainplugin::NativeLocomotive> plugin;
        void step(double dt, const simulation::EngineInputs& inputs, simulation::EngineDemands& demands) override {
            plugin->step(dt, inputs, demands);
        }
        // A Luau plugin's OnSave() data in a saved game.
        void save(simulation::StateWriter& out, std::string_view prefix) const override { plugin->save(out, prefix); }
        void restore(const simulation::StateReader& in, std::string_view prefix) override { plugin->restore(in, prefix); }
    };
    auto forward = std::make_unique<Forward>();
    forward->plugin = native_;
    // A Luau plugin that fails hands the car to the keyboard's module
    // (drop_failed_native lets the plugin go).
    if (driver_) native_->set_fallback(std::make_unique<simulation::KeyboardController>(driver_, true));
    unit.train->set_module(native_car_, std::move(forward));
    native_->set_player(true);
    if (cab_) {
        for (const auto& s : cab_->description().switches) {
            for (std::size_t k = 0; k < s.keys.size() && k < 2; ++k) {
                const auto key = parse_cab_key(s.keys[k]);
                if (!key.key) continue;
                const int direction = s.keys.size() >= 2 ? (k == 0 ? 1 : -1) : 0;
                native_bindings_.push_back({s.id, key.key, key.shift, key.ctrl, direction});
            }
        }
    }
}

// A Luau plugin failed (docs/mods-api.md §7): its car's module is the
// keyboard's from then (NativeLocomotive's fallback), the keys and the cab
// the keyboard driver's.
void TrainView::drop_failed_native() {
    std::fprintf(stderr, "%s\n", trf("native plugin: %s stopped; the keyboard drives car %zu", native_->plugin_name().c_str(), native_car_ + 1).c_str());
    native_.reset();
    native_car_ = SIZE_MAX;
    native_bindings_.clear();
    native_going_down_.clear();
}

// RTS's click and step rules (0x437AA4) for a native cab: one key steps up
// and back down between the ends; two keys step one way each.
void TrainView::native_operate(const std::uint32_t id, const int direction) {
    if (!native_) return;
    auto& controls = native_->cab().controls();
    if (id >= controls.size()) return;
    const auto& c = controls[id];
    const int states = static_cast<int>((std::max)(c.states, 1u));
    int target = static_cast<int>(std::lround(c.target));
    if (direction != 0) {
        target = std::clamp(target + direction, 0, states - 1);
    } else {
        bool& down = native_going_down_[id];
        if (target >= states - 1) down = true;
        if (target <= 0) down = false;
        target = std::clamp(target + (down ? -1 : 1), 0, states - 1);
    }
    if (static_cast<float>(target) == c.target) return;
    if (!native_->operate(static_cast<OrtsHandle>(id), static_cast<float>(target))) message_ = tr("the locomotive refuses that");
}

std::optional<CabView::AirGauges> TrainView::air_gauges(const Unit& unit, const std::size_t car) const {
    // Another computer's train (at its controls as a helper or an owner):
    // its gauges as its owner's (or the server's) cab shows them, streamed.
    if (unit.remote) return std::nullopt;
    if (!gauges_air_loaded_) {
        gauges_air_loaded_ = true;
        gauges_air_ = remembered("gauges_openrts_air").value_or("1") == "1";
    }
    if (!gauges_air_ || !unit.train) return std::nullopt;
    const auto& cars = unit.train->cars();
    if (car >= cars.size()) return std::nullopt;
    const auto& state = cars[car];
    // The ТЦ needles the higher of the train brake's and the independent
    // brake's, as Brakes.dll's (Wagon +52 / +96) and openRTS's cab brakes'
    // (testers 2026-11-19: on the 2ТЭ116 the gauge stood at 0 with the 254
    // applied, F5 "3.70 (вспом.)").
    float equalising = -1.0f;
    if (const auto* asked = unit.train->demands_of(car); asked && asked->equalising_kept >= 0.0f)
        equalising = asked->equalising_kept;
    return CabView::AirGauges{.pipe = state.pipe,
                              .cylinder = (std::max)(state.cylinder, state.independent),
                              .main_reservoir = state.main_reservoir,
                              .equalising = equalising};
}

const trainplugin::BrakesParameters& TrainView::brakes_parameters_of(const formats::EngineDefinition& engine) const {
    auto [at, made] = brakes_parameters_.try_emplace(&engine);
    if (made) at->second = trainplugin::brakes_parameters(engine);
    return at->second;
}

const trainplugin::RecorderParameters& TrainView::recorder_parameters_of(const formats::EngineDefinition& engine) const {
    auto [at, made] = recorder_parameters_.try_emplace(&engine);
    if (made) at->second = trainplugin::recorder_parameters(engine);
    return at->second;
}

const dllhost::CarOutput* TrainView::cab_state(const std::size_t car) const {
    const auto* out = cab_state_base(car);
    // openRTS's САВПЭ (docs/savpe.md, stage 3): its screen's texts and the
    // States of its screen and lamp over the unloaded Usavp.dll's, in the
    // cab car it works in (shown with power, hidden without, as the
    // installed one sets them).
    if (!out || helping_ || !savpe_panel_ || car != savpe_car_) return out;
    savpe_output_ = *out;
    const bool on = savpe_panel_->powered();
    for (const int id : {savpe_controls_.screen, savpe_controls_.lamp})
        if (id >= 0 && static_cast<std::size_t>(id) < savpe_output_.displays.size())
            savpe_output_.displays[static_cast<std::size_t>(id)].state = on ? 1u : 0u;
    const auto& texts = savpe_panel_->texts();
    // Beside a Usavp.dll kept for an ИТП: its own screen's objects as the
    // cab file starts them (the DLL's pages would hide labels of ours).
    const formats::CabDisplay* display = nullptr;
    if (legacy_ && legacy_->savpe_beside() && cab_ && car == cab_car_)
        for (const auto& d : cab_->description().displays)
            if (static_cast<int>(d.id) == savpe_controls_.screen) display = &d;
    for (auto& screen : savpe_output_.screens) {
        if (static_cast<int>(screen.display) != savpe_controls_.screen) continue;
        for (std::size_t k = 0; k < screen.texts.size() && k < texts.size(); ++k) screen.texts[k] = texts[k];
        if (display)
            for (std::size_t k = 0; k < screen.objects.size() && k < display->screen.objects.size(); ++k)
                screen.objects[k].state = display->screen.objects[k].initial_state;
    }
    return &savpe_output_;
}

const dllhost::CarOutput* TrainView::cab_state_base(const std::size_t car) const {
    if (helping_) return interior_output(car);
    if (native_ && car == native_car_) return &native_output_;
    const auto* out = legacy_ ? legacy_->output(car) : nullptr;
    // openRTS's cab brake devices: Brakes.dll's gauges and lamps show theirs.
    if (out && !units_.empty() && car < units_.front().cars.size()) {
        const auto* definition = units_.front().cars[car].definition;
        const auto* asked = units_.front().train->demands_of(car);
        if (definition && definition->engine && asked && asked->cab_brakes) {
            const auto& parameters = brakes_parameters_of(*definition->engine);
            patched_output_ = *out;
            trainplugin::show_cab_brakes(parameters, trainplugin::working_cab(definition->engine->brakes_library, out->switches),
                                         *asked->cab_brakes, patched_output_.displays);
            return &patched_output_;
        }
        // A cab whose devices do not work (another section's, not driven:
        // LocoFlags without 1) still shows its car's air, as Brakes.dll's
        // gauges do there (the pipe, the main reservoir, the cylinder; its
        // УР 0). Before 2026-11-26 they all stood at 0 (testers: "ВЛ10 при
        // смене кабины у второй кабины воздух по нулям", "ГР все по 0").
        if (definition && definition->engine && legacy_->own_brakes() && (out->loco_flags & 1u) == 0) {
            const auto& parameters = brakes_parameters_of(*definition->engine);
            const auto& state = units_.front().train->cars()[car];
            simulation::CabBrakeOutput air;
            air.gauge_pipe = state.pipe;
            air.gauge_main_reservoir = state.main_reservoir;
            air.gauge_cylinder = (std::max)(state.cylinder, state.independent);
            patched_output_ = *out;
            trainplugin::show_cab_brakes(parameters, SIZE_MAX, air, patched_output_.displays);
            return &patched_output_;
        }
    }
    // openRTS's valve over Brakes.dll: its УР gauge (BR_MANU1) shows the
    // valve's УР, not the one the DLL keeps for itself.
    if (out && legacy_->air() == trainplugin::DllAir::own_valve && !units_.empty() && car < units_.front().cars.size()) {
        const auto* definition = units_.front().cars[car].definition;
        // The working cab's gauge (BR_MANU<k>; the ЭП20's second cab: 100).
        int gauge = -1;
        if (definition && definition->engine) {
            const auto& all = definition->engine->brakes_library;
            const auto cab = trainplugin::working_cab(all, out->switches);
            gauge = cab == 0 ? all.equalising_gauge : all.for_cab(cab).equalising_gauge;
        }
        const auto* asked = units_.front().train->demands_of(car);
        // Cut off the pipe (double traction, the 367) it still shows its own УР.
        if (gauge >= 0 && static_cast<std::size_t>(gauge) < out->displays.size() && asked && asked->equalising_kept >= 0.0f) {
            patched_output_ = *out;
            patched_output_.displays[static_cast<std::size_t>(gauge)].value = asked->equalising_kept;
            return &patched_output_;
        }
    }
    return out;
}

const dllhost::CarOutput* TrainView::interior_output(const std::size_t car) const {
    if (helping_) {
        if (const auto shown = helper_shown_.find(car); shown != helper_shown_.end()) return &shown->second;
        const auto it = helper_outputs_.find(car);
        return it != helper_outputs_.end() ? &it->second : nullptr;
    }
    return legacy_ && legacy_->has_dll(car) ? legacy_->output(car) : nullptr;
}

bool TrainView::aboard(const Unit& unit, const std::size_t u) const noexcept {
    return u == 0 && (unit.role == Role::driven || (helping_ != 0 && unit.train && unit.train->id() == helping_));
}

std::string TrainView::add_guest_driver(const std::vector<std::uint32_t>& cars) {
    if (units_.empty() || units_.front().role != Role::driven || units_.front().remote) return "not driving a local train";
    if (guest_driver_ && guest_keys_ == cars) return {};
    auto& unit = units_.front();
    std::vector<std::size_t> indices;
    for (const auto key : cars) {
        for (std::size_t i = 0; i < unit.cars.size(); ++i)
            if (unit.cars[i].key == key) {
                indices.push_back(i);
                break;
            }
    }
    if (indices.empty()) return "no cars of that group here";
    guest_driver_ = simulation::attach_keyboard_group(driven(), indices);
    if (!guest_driver_) return "no engine in that group";
    guest_keys_ = cars;
    std::cout << "net: a guest drives " << indices.size() << " car(s) of this train" << std::endl;
    return {};
}

void TrainView::remove_guest_driver() {
    if (guest_mode_ || !guest_driver_) return;
    guest_driver_.reset();
    guest_keys_.clear();
    // The host's own keyboard driver takes its engines back.
    if (!units_.empty() && units_.front().role == Role::driven) reattach_driver();
}

void TrainView::apply_guest_control(const float throttle, const int reverser, const std::uint8_t brake,
                                    const float independent, const bool sanding, const bool ep_brake,
                                    const float ep_target) {
    if (!guest_driver_ || guest_mode_) return;
    auto& d = *guest_driver_;
    d.throttle = static_cast<std::uint32_t>((std::max)(0.0f, (std::min)(throttle, static_cast<float>(d.notches))));
    d.reverser = reverser < 0 ? -1 : reverser > 0 ? 1 : 0;
    d.brake = static_cast<simulation::DriverHandles::BrakeHandle>((std::min)(brake, std::uint8_t{6}));
    d.independent = std::clamp(independent, 0.0f, 4.0f);
    d.sanding = sanding;
    d.ep_brake = ep_brake;
    d.ep_target = std::max(0.0f, ep_target);
}

std::string TrainView::drive_as_guest(const std::uint64_t id, const std::vector<std::uint32_t>& cars) {
    if (guest_mode_) stop_driving_as_guest();
    if (const auto problem = help(id); !problem.empty()) return problem;
    guest_mode_ = true;
    guest_keys_ = cars;
    guest_driver_ = std::make_shared<simulation::DriverHandles>();
    driver_ = guest_driver_;
    message_ = "Вы следуете в режиме двойной тяги. Управление локомотивом сохранено";
    std::cout << "net: " << message_ << std::endl;
    return {};
}

void TrainView::stop_driving_as_guest() {
    if (!guest_mode_) return;
    guest_mode_ = false;
    guest_driver_.reset();
    guest_keys_.clear();
    driver_.reset();
    stop_helping();
}

audio::SoundCategory TrainView::sound_category(const Unit& unit, const std::size_t u) const noexcept {
    return aboard(unit, u) ? audio::SoundCategory::own_train : audio::SoundCategory::other_trains;
}

std::string TrainView::help(const std::uint64_t id, const std::size_t seat, const bool owner, const int guest, const bool by_server) {
    guest_hands_ = guest != 1;
    if (helping_ == id) {
        helping_owner_ = owner;
        helping_by_server_ = by_server && guest == 0;
        return {};
    }
    const auto feet = engineer_.feet();
    const bool on_foot = engineer_.mode() == Engineer::Mode::outside;
    auto* unit = find_unit(id);
    if (!unit || !unit->remote) return "no such train of another player here";
    stop_helping();
    unit = find_unit(id);
    // His own driven train stands meanwhile (as when he takes another of his
    // trains: its DLLs wait in the host), to be driven again after.
    helper_own_ = 0;
    if (!units_.front().remote && units_.front().role == Role::driven) {
        helper_own_ = units_.front().train->id();
        if (legacy_) legacy_->release_keys();
        units_.front().role = Role::standing;
        attach_role(units_.front());
    }
    const auto index = static_cast<std::size_t>(unit - units_.data());
    if (index != 0) std::swap(units_.front(), units_[index]);
    helping_ = id;
    helping_owner_ = owner;
    helping_by_server_ = by_server && guest == 0;
    helper_outputs_.clear();
    helper_hands_.clear();
    set_engineer(false);
    native_.reset();
    driver_.reset();
    follow_ = false;
    // The cab of the seat's engine, else the engineer's first; the stream
    // fills it.
    attach_cab(seat);
    if (!cab_ && seat != SIZE_MAX) attach_cab(SIZE_MAX);
    LegacyCab::Remote remote;
    remote.output = [this](const std::size_t car) { return interior_output(car); };
    remote.cab = [this](const std::size_t car) -> const formats::CabDescription* {
        if (car == cab_car_ && cab_) return &cab_->description();
        if (car == engineer_car_ && visit_cab_) return &visit_cab_->description();
        return nullptr;
    };
    remote.operate = [this](const std::size_t car, const std::uint32_t switch_id, const std::uint32_t state) {
        if (!guest_hands_) {
            message_ = tr("A guest: its owners have not given you the controls.");
            return;
        }
        helper_hands_.push_back({.kind = HelperHand::Kind::operate, .car = car, .id = switch_id, .state = state});
        // Shown at once: the engineer's answer comes with the next stream.
        if (const auto it = helper_outputs_.find(car); it != helper_outputs_.end() && switch_id < it->second.switches.size()) {
            it->second.switches[switch_id].set_state = state;
        }
    };
    remote.drag = [this](const std::size_t car, const std::uint32_t switch_id, const float delta, const bool release) {
        if (!guest_hands_) return;
        helper_hands_.push_back({.kind = HelperHand::Kind::drag, .car = car, .id = switch_id, .delta = delta, .release = release});
    };
    helper_cab_ = LegacyCab::remote(std::move(remote), cab_car_);
    // Into the engineer's cab: now, or once its cab has loaded (2026-11-28:
    // a helper taken before it had stayed in the free camera, "flying").
    if (guest != 0) {
        // A guest: on his feet at the door he came to (the vestibule's or
        // the cab's), in through it as into any.
        follow_train(id);
        if (seat != SIZE_MAX && on_foot) walk_up_to_cab(seat, feet);
        message_ = trf("Aboard %s as a guest.", units_.front().name.c_str());
        const std::size_t aboard = seat == SIZE_MAX ? 0 : seat + 1;
        std::cout << (guest == 2 ? trf("net: the player comes aboard train %s as a guest at car %zu, with the controls", units_.front().name.c_str(),
                                       aboard)
                                 : trf("net: the player comes aboard train %s as a guest at car %zu", units_.front().name.c_str(), aboard))
                  << std::endl;
        return {};
    }
    if (cab_) set_engineer(true);
    helper_enter_pending_ = !cab_;
    follow_train(id);
    // The server runs it: he is its engineer, not anyone's helper (testers
    // 2026-12-13: "given a train, it says I am a helper").
    message_ = helping_by_server_ ? trf("You drive %s; the server computes the train.", units_.front().name.c_str())
               : owner            ? trf("%s is yours with others: at its controls.", units_.front().name.c_str())
                                  : trf("You help the engineer of %s: its cab is his.", units_.front().name.c_str());
    std::cout << (helping_by_server_ ? trf("net: the player drives train %s (the server computes it), cab car %zu", units_.front().name.c_str(),
                                           cab_car_ + 1)
                                     : trf("net: the player helps in train %s, cab car %zu", units_.front().name.c_str(), cab_car_ + 1))
              << std::endl;
    return {};
}

void TrainView::stop_helping() {
    if (!helping_) return;
    const auto own = std::exchange(helper_own_, 0);
    if (helper_cab_) helper_cab_->release_keys();
    helper_cab_.reset();
    helper_outputs_.clear();
    helper_hands_.clear();
    helping_ = 0;
    helping_owner_ = helping_by_server_ = false;
    set_engineer(false);
    cab_.reset();
    visit_cab_.reset();
    cab_requested_ = false;
    visit_requested_ = false;
    cab_car_ = SIZE_MAX;
    engineer_car_ = SIZE_MAX;
    std::cout << tr("net: the player helps no more") << std::endl;
    // His own train again, its DLLs where they waited.
    if (own && find_unit(own)) {
        if (const auto problem = set_role(own, Role::driven); !problem.empty()) {
            std::cout << trf("net: back to his train: %s", problem.c_str()) << std::endl;
        } else if (cab_) {
            set_engineer(true);
        }
    }
}

void TrainView::set_helper_output(const std::size_t car, dllhost::CarOutput output) {
    if (!helping_ || units_.empty() || car >= units_.front().cars.size()) return;
    // Its cab triggers play once, in the cab sound (update_cab_sound).
    auto& pending = sounds_of(units_.front().cars[car]).cab_triggers;
    for (const auto code : output.sound_cab) pending.push_back(code);
    output.sound_cab.clear();
    // The libraries' (update_aux_sounds plays them for the helper).
    auto& aux = sounds_of(units_.front().cars[car]).aux_triggers;
    if (aux.size() < output.aux_sound.size()) aux.resize(output.aux_sound.size());
    for (std::size_t k = 0; k < output.aux_sound.size(); ++k) {
        for (const auto code : output.aux_sound[k].triggers) aux[k].push_back(code);
        output.aux_sound[k].triggers.clear();
    }
    // A switch the hands moved stays shown there until the engineer's answer.
    helper_outputs_[car] = std::move(output);
}

std::size_t TrainView::helper_car() const noexcept {
    if (!helping_ || !engineer_.inside()) return SIZE_MAX;
    return engineer_car_;
}

std::string TrainView::helper_hand(const HelperHand& hand) {
    if (!legacy_ || units_.empty() || units_.front().role != Role::driven || units_.front().remote) return "not driving a DLL train";
    if (hand.car >= units_.front().cars.size() || !legacy_->has_dll(hand.car)) return "no DLL in that car";
    if (hand.kind == HelperHand::Kind::operate) {
        return legacy_->operate_switch(hand.car, hand.id, hand.state) ? "done" : "refused by the DLL";
    }
    legacy_->drag_switch(hand.car, hand.id, hand.delta, hand.release);
    return "done";
}

std::optional<dllhost::CarOutput> TrainView::helper_output(const std::size_t car) {
    if (units_.empty() || units_.front().role != Role::driven || units_.front().remote || !legacy_) return std::nullopt;
    if (car >= units_.front().cars.size() || !legacy_->has_dll(car)) return std::nullopt;
    helper_watched_until_[car] = helper_clock_ + 3.0;
    const auto* out = cab_state(car);
    if (!out) return std::nullopt;
    // The cab only: the exterior's sounds, lights and doors reach the
    // helper as every other client's (the trains' own packages). The
    // libraries' sounds with the triggers since the last (the САВПЭ's
    // voice, heard in the cab).
    dllhost::CarOutput copy = *out;
    copy.sound_ext.clear();
    copy.messages.clear();
    auto& aux = helper_aux_triggers_[car];
    for (std::size_t k = 0; k < copy.aux_sound.size(); ++k) copy.aux_sound[k].triggers = k < aux.size() ? std::exchange(aux[k], {}) : std::vector<std::uint16_t>{};
    copy.exhausts.clear();
    copy.doors.clear();
    copy.light_flags.clear();
    copy.sound_cab = std::exchange(helper_triggers_[car], {});
    return copy;
}

void TrainView::helper_keep_triggers(const std::size_t car, const dllhost::CarOutput& unsent) {
    auto& cab = helper_triggers_[car];
    cab.insert(cab.begin(), unsent.sound_cab.begin(), unsent.sound_cab.end());
    auto& aux = helper_aux_triggers_[car];
    if (aux.size() < unsent.aux_sound.size()) aux.resize(unsent.aux_sound.size());
    for (std::size_t k = 0; k < unsent.aux_sound.size(); ++k)
        aux[k].insert(aux[k].begin(), unsent.aux_sound[k].triggers.begin(), unsent.aux_sound[k].triggers.end());
}

void TrainView::change_cab(const std::size_t car) {
    if (units_.empty() || units_.front().role != Role::driven || car == cab_car_) return;
    auto& unit = units_.front();
    if (car >= unit.cars.size() || !unit.cars[car].definition || !unit.cars[car].definition->engine) return;
    // The cab he walked into is swapped in; one he is not in (boarding
    // another train at its door) is made here.
    std::unique_ptr<CabView> made;
    if (car != engineer_car_ || !visit_cab_) {
        made = take_cab(car);
        if (!made) return;
    }
    if (legacy_ && legacy_->has_dll(car)) {
        if (!legacy_->enter(car, *unit.train)) return;
    } else if (legacy_ && legacy_->has_dll(cab_car_)) {
        return; // a DLL train's other engines without a DLL are not driven from
    }
    if (made) {
        visit_cab_ = std::move(made);
        visit_requested_ = false;
    }
    // The cab he walked into is the one driven now.
    std::swap(cab_, visit_cab_);
    std::swap(cab_requested_, visit_requested_);
    std::swap(cab_loading_, visit_loading_);
    const auto old = cab_car_;
    cab_car_ = car;
    engineer_car_ = car;
    // Walked in: the train's head waits till he sits down here (active_cab_rear).
    put_at_desk_ = false;
    // The cab driven from before stays in its car with its doors.
    keep_cab(old, std::move(visit_cab_));
    if (!legacy_) {
        // The keyboard driver: the new engine is master; its handles start
        // where a cab not driven from stands.
        auto& train = *unit.train;
        const auto keep = driver_ ? std::optional<simulation::DriverHandles>{*driver_} : std::nullopt;
        for (std::size_t i = 0; i < train.cars().size(); ++i) train.set_module(i, nullptr);
        driver_ = simulation::attach_keyboard_driver(train, car);
        if (driver_ && keep) {
            const auto notches = driver_->notches;
            *driver_ = *keep;
            driver_->notches = notches;
            driver_->throttle = 0;
            driver_->reverser = 0;
        }
        native_.reset();
        attach_native();
    }
    message_ = trf("the cab of car %zu is driven now", car + 1);
    // Who is master is the DLL's choice (its ChangeLoco: the cab left must
    // be given up, its reverser at 0 and so on). Refused, the old cab's
    // switches still work the train, this one's nothing (2026-11-28: an
    // ЭП2Д's compressors, valve and pipe dead from its other cab). Told
    // for a driving cab only: walking through an ЭП2Д's salons enters each
    // motor and trailer car too, and their refusal means nothing.
    const bool desk = unit.cars[car].definition->engine->cab_view || (cab_ && !cab_->description().chairs.empty());
    if (desk && legacy_ && legacy_->has_dll(car)) {
        const auto* mine = legacy_->output(car);
        if (mine && (mine->loco_flags & 1u) == 0) {
            std::size_t master = unit.cars.size();
            for (std::size_t i = 0; i < unit.cars.size(); ++i)
                if (const auto* out = legacy_->output(i); out && (out->loco_flags & 1u)) master = i;
            message_ = master < unit.cars.size() ? trf("This cab does not drive the train: car %zu's cab does. Go there and give it up as the locomotive wants it (usually the reverser key or handle to 0 and taken out), then come back here", master + 1)
                                                 : trf("the cab of car %zu is not in charge (its locomotive's DLL refused)", car + 1);
            std::cout << (master < unit.cars.size() ? trf("cab change: car %zu not made master by its DLL, car %zu still is", car + 1, master + 1)
                                                    : trf("cab change: car %zu not made master by its DLL", car + 1))
                      << std::endl;
        }
    }
}

bool TrainView::keyboard_captured() const noexcept {
    // At the controls of another's train (a helper, an owner, a guest): its
    // cab's keys are his as in his own cab, not openRTS's (2026-11-30: T and
    // L, the ЭД9М's ЭПТ and cab light, showed the track and signal labels).
    if (helping_ && helper_cab_) return helper_cab_->keyboard() && cab_keys_live();
    if (!units_.empty() && units_.front().remote) return false; // not his train
    return ((legacy_ && legacy_->keyboard()) || native_) && cab_keys_live();
}

void TrainView::toggle_walk_objects() {
    walk_objects_ = !walk_objects_;
    message_ = walk_objects_ ? trf("On foot: collides with objects again (%s: walk through them)", walk_collision_key_name())
                             : trf("On foot: walks through objects, only the ground and the trains hold him (%s: collide again)",
                                   walk_collision_key_name());
    show_note(message_);
    std::cout << (walk_objects_ ? tr("walking: collides with objects") : tr("walking: through objects")) << std::endl;
}

std::string TrainView::cab_not_driving() const {
    if (!legacy_ || units_.empty() || units_.front().role != Role::driven || units_.front().remote || helping_) return {};
    const auto& unit = units_.front();
    if (cab_car_ >= unit.cars.size() || engineer_car_ != cab_car_ || !engineer_.inside() || !legacy_->has_dll(cab_car_)) return {};
    // A driving cab (as change_cab tells it): not a motor car's salon.
    const auto* definition = unit.cars[cab_car_].definition;
    if (!definition || !definition->engine || !(definition->engine->cab_view || (cab_ && !cab_->description().chairs.empty()))) return {};
    const auto* mine = legacy_->output(cab_car_);
    if (!mine || (mine->loco_flags & 1u) != 0) return {};
    // Only when another cab of it drives: a cold train has none.
    for (std::size_t i = 0; i < unit.cars.size(); ++i)
        if (const auto* out = i != cab_car_ ? legacy_->output(i) : nullptr; out && (out->loco_flags & 1u) != 0)
            return trf("This cab does not drive the train: car %zu's cab does. Go there and give it up as the locomotive wants it (usually the reverser key or handle to 0 and taken out), then come back here", i + 1);
    return {};
}

void TrainView::show_note(const std::string& text, const double seconds) {
    screen_note_ = text;
#ifdef OPENRTS_HAS_IMGUI
    screen_note_until_ = ImGui::GetTime() + seconds;
#else
    (void)seconds;
#endif
}

void TrainView::set_object_collides(const std::int32_t tile_x, const std::int32_t tile_z, const std::uint32_t uid, const bool collides) {
    if (collides) {
        collision_off_.erase({tile_x, tile_z, uid});
    } else {
        collision_off_.insert({tile_x, tile_z, uid});
    }
    std::cout << (collides ? trf("object %u of world tile %d, %d: collision on", uid, tile_x, tile_z)
                           : trf("object %u of world tile %d, %d: collision off", uid, tile_x, tile_z))
              << std::endl;
}

bool TrainView::engineer_action_at_hand() const {
    if (car_menu_ || !engineer_.active() || !engineer_.on_foot()) return false;
    return offers_enter(board_prompt_) || offers_enter(engineer_.prompt());
}

void TrainView::spring_brake_handles() {
    // Brakes.dll's springs with openRTS's cab brake devices (trainplugin::
    // brake_springs): the 254's release and the КПТ's last position back
    // once neither their key nor the mouse holds them. Brakes.dll, still
    // loaded, does the same (its GetAsyncKeyState); without it they are
    // these.
    if (!legacy_ || helping_ || units_.empty() || units_.front().remote) return;
    const auto car = driven_car();
    const auto& unit = units_.front();
    if (car == SIZE_MAX || car >= unit.cars.size() || !unit.cars[car].definition || !unit.cars[car].definition->engine) return;
    const auto* asked = unit.train->demands_of(car);
    if (!asked || !asked->cab_brakes) return;
    const auto* out = legacy_->output(car);
    if (!out) return;
    const auto& parameters = brakes_parameters_of(*unit.cars[car].definition->engine);
    for (const auto& spring : trainplugin::brake_springs(parameters)) {
        if (spring.id < 0 || static_cast<std::size_t>(spring.id) >= out->switches.size()) continue;
        if (out->switches[static_cast<std::size_t>(spring.id)].state != spring.from) continue;
        if (mouse_down_ || legacy_->key_held(static_cast<std::uint32_t>(spring.id), spring.direction)) continue;
        // Once, and again only if it is still there half a second later: the
        // handle goes back over some steps, and each set played the switch's
        // sound (testers 2026-11-29: the КПТ back from I to II sounded many
        // times).
        const double now = step_time();
        if (const auto asked = spring_asked_.find(spring.id); asked != spring_asked_.end() && now - asked->second < 0.5) continue;
        spring_asked_[spring.id] = now;
        legacy_->set_switch(static_cast<std::uint32_t>(spring.id), spring.to);
    }
}

bool TrainView::control_in_hand() const noexcept {
    const LegacyCab* hands = helping_ ? helper_cab_.get() : legacy_.get();
    return hands && hands->dragging();
}

audio::SoundCamera TrainView::sound_camera() const noexcept {
    // RTS (0x44AB7C, docs/sound.md): outside - on foot, the free or an
    // outside camera, the head out of a window - the ExternalCam groups; in
    // the driven car the CabCam ones; in another car of the train the
    // PassengerCam ones.
    if (!viewing_inside() || engineer_.heading_out()) return audio::SoundCamera::external;
    return engineer_car_ == cab_car_ ? audio::SoundCamera::cab : audio::SoundCamera::passenger;
}

bool TrainView::cab_keys_live() const noexcept {
    if (engineer_.mode() == Engineer::Mode::off) return true;
    return engineer_.inside() && engineer_car_ == cab_car_;
}

std::vector<std::pair<std::string, std::string>> TrainView::cab_assigned_keys() const {
    std::vector<std::pair<std::string, std::string>> out;
    const formats::CabDescription* sd = nullptr;
    if (const auto* cab = engineer_cab()) sd = &cab->description();
    else if (cab_) sd = &cab_->description();
    if (!sd) return out;
    for (const auto& s : sd->switches) {
        std::string what = s.hint.empty() ? s.name : s.hint;
        while (!what.empty() && what.back() == ' ') what.pop_back();
        for (const auto& k : s.keys) out.emplace_back(k, what);
    }
    return out;
}

std::optional<std::pair<std::uint64_t, std::uint64_t>> TrainView::cut_train(const std::uint64_t id, const std::size_t index,
                                                                           const bool close_cocks, const bool keep_open) {
    auto* unit = find_unit(id);
    if (!unit || index == 0 || index >= unit->cars.size()) return std::nullopt;
    const auto unit_index = static_cast<std::size_t>(unit - units_.data());
    const auto before = units_.size();
    // The train keeps the cars before the cut (Train::uncouple gives the
    // rear part a train of its own); the cocks at the joint closed.
    split(unit_index, index, close_cocks, keep_open, false);
    if (units_.size() != before + 1) return std::nullopt;
    const auto rear = units_[unit_index].train->id() == id ? units_.back().train->id() : units_[unit_index].train->id();
    return std::pair{id, rear};
}

std::optional<std::size_t> TrainView::driver_car(const std::size_t unit_index) const {
    if (unit_index >= units_.size()) return std::nullopt;
    const auto& unit = units_[unit_index];
    // The driver stays in the cab he drives from; without one, with the
    // master engine, the first engine (attach_keyboard_driver).
    if (unit_index == 0 && cab_car_ < unit.cars.size()) return cab_car_;
    for (std::size_t i = 0; i < unit.cars.size(); ++i)
        if (unit.cars[i].definition && unit.cars[i].definition->engine) return i;
    return std::nullopt;
}

bool TrainView::ask_cut(const std::size_t unit_index, const std::size_t index, const bool close_cocks, const bool keep_open) {
    if (!structure_by_server() || unit_index >= units_.size()) return false;
    const auto& unit = units_[unit_index];
    if (unit.remote || index == 0 || index >= unit.cars.size()) return false;
    // The part that leaves as split() makes it: the driver stays with his
    // cab (in the driven train) or the master engine.
    const auto master = driver_car(unit_index);
    const bool front_part = unit_index == 0 && master && *master >= index;
    cut_asks_.push_back({.train = unit.train->id(), .index = index, .front_part = front_part, .close_cocks = close_cocks, .keep_open = keep_open});
    if (cut_asks_.size() > 16) cut_asks_.erase(cut_asks_.begin());
    return true;
}

void TrainView::ask_coupling(const simulation::Train& ours, const simulation::Train& other, const bool front, const bool other_front) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto pair = std::pair{(std::min)(ours.id(), other.id()), (std::max)(ours.id(), other.id())};
    // Held at the buffers till the server's answer: asked again after a
    // second (the answer lost, or refused as the trains moved on).
    if (const auto it = coupling_asked_at_.find(pair); it != coupling_asked_at_.end() && now - it->second < 1.0) return;
    for (auto it = coupling_asked_at_.begin(); it != coupling_asked_at_.end();) it = now - it->second > 10.0 ? coupling_asked_at_.erase(it) : std::next(it);
    coupling_asked_at_[pair] = now;
    coupling_asks_.push_back({.train = ours.id(), .other = other.id(), .front = front, .other_front = other_front});
    if (coupling_asks_.size() > 16) coupling_asks_.erase(coupling_asks_.begin());
}

void TrainView::split(const std::size_t unit_index, const std::size_t index, const bool close_cocks, const bool keep_open,
                      const bool announce) {
    if (unit_index >= units_.size()) return;
    auto& unit = units_[unit_index];
    const auto keys = driven_keys();
    const auto master = driver_car(unit_index);
    const auto from = unit.train->id();
    const auto scenario_id = unit.activity_id;
    // The DLLs' states as they are at the cut, for the part that leaves the
    // host (own_state hands them over).
    if (legacy_ && unit.host) {
        std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> dlls;
        if (legacy_->save_state(dlls))
            for (auto& [key, bytes] : dlls) parted_dlls_[key] = std::move(bytes);
    }
    auto cut_train = unit.train->uncouple(index, close_cocks, keep_open);
    if (!cut_train) return;
    // Couplers left open close again once the parts are 2 m apart
    // (step_parted), whoever cut there. Until 2026-12-05 only the car
    // menu's cut was followed: one from Track control's "Uncouple cars",
    // the server's or another player's kept its couplers open for good, and
    // the parts only pushed (found looking into the testers' 750 mm cars,
    // whose own case was the coupling Velocity, fixed in v0.58.0).
    if (keep_open && index > 0 && index < unit.cars.size())
        parted_.push_back({unit.cars[index - 1].key, unit.cars[index].key});
    Unit cut;
    cut.train = std::move(cut_train);
    const auto split_at = unit.cars.begin() + static_cast<std::ptrdiff_t>(index);
    cut.cars.assign(std::make_move_iterator(split_at), std::make_move_iterator(unit.cars.end()));
    unit.cars.erase(split_at, unit.cars.end());
    // The driver goes with the master engine: the halves (each one's train
    // and cars) change places, what the unit is (its role, name, DLL host,
    // scenario train) stays with the driver's. Until 2026-12-11 the whole
    // units changed places: with the cab behind the cut (its engine last, a
    // train pushed) the driven role went with the cars cut off, the player
    // out of his cab and his handles on those cars (testers).
    const bool swapped = unit_index == 0 && master && *master >= index;
    if (swapped) {
        std::swap(unit.train, cut.train);
        std::swap(unit.cars, cut.cars);
    }
    if (scenario_id) {
        // A scenario's train (activity.pdf 4.2 45, SetDefaultUncouple): the
        // part with MainWagon keeps its id (else the driver's, else the
        // head), the other is the rule's NewID; UncoupleCars hears of it.
        const auto rule = uncouple_rules_.find(*scenario_id);
        const auto has = [&](const Unit& part, const std::pair<ActivityId, std::uint32_t>& car) {
            return std::any_of(part.cars.begin(), part.cars.end(), [&](const Car& c) { return c.activity_origin == car.first && c.uid == car.second; });
        };
        // `unit` is the driver's part when he drives this train, else the head.
        bool unit_keeps = true;
        if (rule != uncouple_rules_.end() && rule->second.main) unit_keeps = !has(cut, *rule->second.main);
        auto& keeper = unit_keeps ? unit : cut;
        auto& other = unit_keeps ? cut : unit;
        keeper.activity_id = scenario_id;
        other.activity_id = rule != uncouple_rules_.end() && rule->second.new_id ? rule->second.new_id : std::nullopt;
        if (&other == &cut && rule != uncouple_rules_.end() && rule->second.standing) cut.role = Role::standing;
        ActivityCut report{.train = *scenario_id, .head = swapped ? cut.cars.size() : unit.cars.size(),
                           .tail = swapped ? unit.cars.size() : cut.cars.size(), .cut = {}};
        for (const auto& c : other.cars) if (c.activity_origin) report.cut.emplace_back(*c.activity_origin, c.uid);
        activity_cuts_.push_back(std::move(report));
        if (activity_cuts_.size() > 16) activity_cuts_.erase(activity_cuts_.begin());
        std::cout << (other.activity_id ? trf("activity: train %u %u cut: %zu cars keep it, %zu are %u %u", scenario_id->first,
                                              scenario_id->second, keeper.cars.size(), other.cars.size(), other.activity_id->first,
                                              other.activity_id->second)
                                        : trf("activity: train %u %u cut: %zu cars keep it, %zu are unnamed", scenario_id->first,
                                              scenario_id->second, keeper.cars.size(), other.cars.size()))
                  << std::endl;
    }
    if (announce) {
        cuts_.push_back({from, unit.train->id(), cut.train->id(), index, swapped});
        if (cuts_.size() > 16) cuts_.erase(cuts_.begin());
    }
    for (std::size_t i = 0; i < cut.train->cars().size(); ++i) cut.train->set_module(i, nullptr);
    cut.name = unit.name + " (cut)";
    cut.freight = unit.freight;
    cut.category = unit.category; // a part keeps its train's (RTS: the new train takes its kind)
    // RTS: the part cut off keeps the train's flag 4 and its DLLs run on
    // (0x4EEC50, 0x424488).
    cut.host = unit.host && legacy_ != nullptr;
    unit.settle();
    cut.settle();
    const bool host = unit.host && legacy_ != nullptr;
    units_.push_back(std::move(cut));
    if (unit_index == 0) {
        reattach_driver(&keys);
    } else {
        attach_role(units_[unit_index]);
        if (host) reconsist_host();
    }
}

bool TrainView::join_trains(const std::uint64_t survivor, const std::uint64_t absorbed, const bool at_front,
                            const bool other_front, const double gap) {
    auto* s = find_unit(survivor);
    auto* a = find_unit(absorbed);
    if (!s || !a || s == a || !s->train->placed() || !a->train->placed()) return false;
    s->train->set_asleep(false);
    if (!s->train->couple(*a->train, at_front, other_front, (std::max)(gap, 0.0))) return false;
    const auto merged = merge_units(s->train.get(), a->train.get(), at_front, at_front == other_front, false);
    if (merged >= units_.size()) return false;
    message_ = trf("coupled: %zu cars; the hoses and cocks by hand (the car menu at the joint)", units_[merged].cars.size());
    return true;
}

std::size_t TrainView::merge_units(const simulation::Train* survivor_train, const simulation::Train* absorbed_train,
                                   const bool absorbed_ahead, const bool absorbed_turned, const bool announce) {
    const auto keys = driven_keys();
    const auto find = [&](const simulation::Train* train) {
        return static_cast<std::size_t>(std::find_if(units_.begin(), units_.end(), [&](const Unit& unit) {
                                            return unit.train.get() == train;
                                        }) - units_.begin());
    };
    const auto s = find(survivor_train);
    const auto a = find(absorbed_train);
    if (s >= units_.size() || a >= units_.size() || s == a) return units_.size();
    if (announce) {
        couplings_.push_back({units_[s].train->id(), units_[a].train->id(), absorbed_ahead, absorbed_turned});
        if (couplings_.size() > 16) couplings_.erase(couplings_.begin());
    }
    // A scenario's trains (CoupleCars): the survivor keeps its id, or takes
    // the absorbed one's when it has none.
    if (units_[s].activity_id && units_[a].activity_id) activity_couplings_.emplace_back(*units_[s].activity_id, *units_[a].activity_id);
    if (!units_[s].activity_id) units_[s].activity_id = units_[a].activity_id;
    const bool host = units_[s].host || units_[a].host;
    auto absorbed_cars = std::move(units_[a].cars);
    if (absorbed_turned) {
        std::reverse(absorbed_cars.begin(), absorbed_cars.end());
        for (auto& car : absorbed_cars) car.flipped = !car.flipped;
    }
    auto& cars = units_[s].cars;
    if (absorbed_ahead) {
        absorbed_cars.insert(absorbed_cars.end(), std::make_move_iterator(cars.begin()), std::make_move_iterator(cars.end()));
        cars = std::move(absorbed_cars);
    } else {
        cars.insert(cars.end(), std::make_move_iterator(absorbed_cars.begin()), std::make_move_iterator(absorbed_cars.end()));
    }
    units_.erase(units_.begin() + static_cast<std::ptrdiff_t>(a));
    const auto survivor = s > a ? s - 1 : s;
    units_[survivor].host = host && legacy_ != nullptr;
    if (survivor == 0) {
        reattach_driver(&keys);
    } else {
        attach_role(units_[survivor]);
        if (units_[survivor].host) reconsist_host();
    }
    units_[survivor].settle();
    return survivor;
}

void TrainView::step_parted() {
    if (parted_.empty()) return;
    std::vector<simulation::Train*> all;
    for (const auto& u : units_) all.push_back(u.train.get());
    std::erase_if(parted_, [&](const PartedJoint& p) {
        const auto a = find_car(p.ahead);
        if (p.behind == 0) {
            if (!a) return true;
            auto& ua = units_[a->first];
            const bool front = p.end == 1;
            if (front ? a->second != 0 : a->second + 1 != ua.cars.size()) return true; // no longer that end
            const auto contact = simulation::end_contact(*ua.train, front, all, 5.0);
            if (contact && contact->gap < 2.0) return false;
            ua.train->set_car_flags(a->second, simulation::Train::CarFlags::coupler_open,
                                    front ? simulation::coupler_open_front : simulation::coupler_open_rear, false);
            return true;
        }
        const auto b = find_car(p.behind);
        if (!a || !b) return true;
        auto& ua = units_[a->first];
        auto& ub = units_[b->first];
        if (a->first == b->first) return true; // coupled again after all
        // The ahead car is its part's last, the behind car its part's first.
        const bool a_front = a->second + 1 != ua.cars.size();
        const bool b_front = b->second == 0 || b->second + 1 != ub.cars.size();
        const auto contact = simulation::end_contact(*ua.train, a_front, all, 5.0);
        const bool together = contact && contact->other == ub.train.get() && contact->gap < 2.0;
        if (together) return false;
        ua.train->set_car_flags(a->second, simulation::Train::CarFlags::coupler_open,
                                a_front ? simulation::coupler_open_front : simulation::coupler_open_rear, false);
        ub.train->set_car_flags(b->second, simulation::Train::CarFlags::coupler_open,
                                b_front ? simulation::coupler_open_front : simulation::coupler_open_rear, false);
        return true;
    });
}

void TrainView::step_trains() {
    OPENRTS_ZONE("trains: physics step");
    step_parted();
    // Another computer's trains are not stepped: their bodies sway at the
    // acceleration their places give (eased over some 0.3 s: the speed
    // comes in steps of a package).
    for (auto& unit : units_) {
        if (!unit.remote || !unit.train || !unit.train->placed()) continue;
        const auto v = static_cast<float>(unit.train->speed());
        const float a = (v - unit.moved_speed) / static_cast<float>(simulation::train_step);
        unit.moved_speed = v;
        unit.moved_acceleration += (std::clamp(a, -3.0f, 3.0f) - unit.moved_acceleration) * 0.15f;
        unit.train->sway_moved(unit.moved_acceleration);
    }
    // The world of trains' step (simulation::step_world, the server's too):
    // the meetings, the sleep, the traffic, the physics, the broken
    // couplers, the paths; what changes the units answered here (the
    // earlier unit survives a coupling, so the driven train keeps its place).
    simulation::WorldHooks hooks;
    hooks.met = [this](const simulation::ContactResult& result) {
        // Ours pushing another computer's train (the pusher): for its owner,
        // NetSession sends it on 10 times a second.
        if (result.push > 0.0f && result.absorbed) {
            for (const auto& unit : units_) {
                if (unit.train.get() != result.absorbed || !unit.remote) continue;
                auto& p = pushes_[unit.train->id()];
                p.train = unit.train->id();
                p.front = result.push_front;
                p.impulse += result.push * static_cast<float>(simulation::train_step);
                break;
            }
        }
        // The driven train's meetings also on the screen and in the log (the
        // Train window may be closed; testers 2026-12-05 saw no word of why
        // the 750 mm cars did not couple). The log takes a repeat (an engine
        // pushing on, every step) after 3 s.
        const auto* driven_train = units_.empty() ? nullptr : units_.front().train.get();
        const bool ours = driven_train && (result.survivor == driven_train || result.absorbed == driven_train);
        const auto tell = [&] {
            if (!ours) return;
            show_note(message_, 4.0);
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (message_ != met_logged_ || now - met_logged_at_ > 3.0) {
                std::cout << message_ << std::endl;
                met_logged_ = message_;
                met_logged_at_ = now;
            }
        };
        // OPENRTS_CONTACT_TRACE (automated runs): a collision's trains, their
        // ends and speeds, the gaps at their ends.
        if (static const bool trace = std::getenv("OPENRTS_CONTACT_TRACE") != nullptr;
            trace && result.outcome == simulation::ContactOutcome::collision) {
            std::vector<simulation::Train*> all;
            for (const auto& u : units_) all.push_back(u.train.get());
            for (const auto* t : {result.survivor, result.absorbed}) {
                if (!t || !t->placed()) continue;
                bool remote = false;
                for (const auto& u : units_)
                    if (u.train.get() == t) remote = u.remote;
                const auto f = t->front_end();
                const auto r = t->rear_end();
                const auto gf = simulation::end_contact(*t, true, all, 5.0);
                const auto gr = simulation::end_contact(*t, false, all, 5.0);
                std::cout << "contact trace: train " << t->id() << (remote ? " remote" : " own") << " cars " << t->cars().size() << " front "
                          << (f ? f->node() : 0) << "/" << (f ? f->offset() : 0.0) << " rear " << (r ? r->node() : 0) << "/"
                          << (r ? r->offset() : 0.0) << " v " << t->cars().front().velocity << ".." << t->cars().back().velocity << " gap front "
                          << (gf ? gf->gap : 99.0) << " rear " << (gr ? gr->gap : 99.0) << " force " << result.force << std::endl;
            }
        }
        if (result.couple_asked && result.survivor && result.absorbed) {
            // The server's to make (structure_by_server): ours asks, held at
            // the buffers till its coupling comes.
            ask_coupling(*result.survivor, *result.absorbed, result.survivor_front, result.absorbed_front);
            message_ = tr("coupling: asked of the server");
            tell();
            return false;
        }
        if (result.outcome != simulation::ContactOutcome::coupled) {
            const bool off = (result.survivor && result.survivor->derailed()) || (result.absorbed && result.absorbed->derailed());
            if (result.outcome == simulation::ContactOutcome::collision)
                message_ = trf("collision: %d kN, over DerailBufferForce", static_cast<int>(result.force / 1000.0));
            else if (result.lock_speed > 0.0f)
                message_ = trf("buffers: too slow for the couplers to lock (under %.2f km/h)", static_cast<double>(result.lock_speed) * 3.6);
            else if (result.held_open)
                message_ = tr("buffers: a coupler is held open (the lever on the buffer) or broken");
            else if (off)
                message_ = tr("buffers: a car off the rails does not couple");
            else {
                // By the types, as RTS's car menu decides (docs/reverse/car-menu.md):
                // two automatic ones couple by touch, the same other type from the
                // menu, different types not at all. Until 2026-12-05 every case
                // said "from the car menu" (testers: a ТУ7 with chain platforms,
                // the menu had no "Couple").
                const auto name = [](const std::uint8_t type) {
                    switch (type) {
                    case 0: return tr("automatic coupler");
                    case 1: return tr("bar coupler");
                    case 2: return tr("chain coupler");
                    default: return tr("unknown coupler");
                    }
                };
                const auto a = result.coupler_types[0];
                const auto b = result.coupler_types[1];
                if (a == 0 && b == 0)
                    message_ = tr("buffers: the couplers did not join");
                else if (a == b)
                    message_ = trf("buffers: %s at both ends: they couple from the car menu, standing close", name(a));
                else
                    message_ = trf("buffers: %s and %s couple neither by touch nor from the car menu (as in RTS)", name(a), name(b));
            }
            tell();
            return false;
        }
        const auto survivor = merge_units(result.survivor, result.absorbed, result.absorbed_ahead, result.absorbed_turned);
        if (survivor >= units_.size()) return false;
        message_ = trf("coupled: %zu cars; the hoses and cocks by hand (the car menu at the joint)", units_[survivor].cars.size());
        tell();
        return true;
    };
    // The traffic trains up against the cars they couple to: coupled, the
    // traffic train going on with them (its path and settings kept).
    hooks.traffic_couple = [this](const std::size_t u, const bool front) {
        if (u >= units_.size()) return;
        const auto n = units_[u].cars.size();
        if (n == 0) return;
        const auto name = units_[u].name;
        if (couple_standing(u, front ? 0 : n - 1, front, true))
            std::cout << trf("traffic %s: coupled, %s", name.c_str(), message_.c_str()) << std::endl;
    };
    hooks.event = [this](const std::size_t u, const simulation::TrainEvent& event) {
        if (u >= units_.size()) return;
        auto& unit = units_[u];
        auto* car = event.car < unit.cars.size() ? &unit.cars[event.car] : nullptr;
        switch (event.kind) {
        case simulation::TrainEventKind::joint:
            if (u == 0) ++joints_;
            if (car) {
                sounds_of(*car).events.push_back(formats::SoundEvent::wagon_on_joint);
                sounds_of(*car).events.push_back(formats::SoundEvent::wagon_on_any_joint);
            }
            break;
        case simulation::TrainEventKind::junction:
            if (u == 0) ++junctions_;
            if (car) sounds_of(*car).events.push_back(formats::SoundEvent::wagon_on_junction);
            break;
        case simulation::TrainEventKind::end_of_track:
            if (u == 0) end_of_track_ = true;
            break;
        case simulation::TrainEventKind::wheel_flat:
            if (car && sounds_of(*car).flats.size() < 16) sounds_of(*car).flats.emplace_back(event.bogie, event.amount);
            break;
        case simulation::TrainEventKind::coupler_break:
            ++coupler_breaks_;
            // By the swing (openRTS's couplers): said in the journal.
            if (event.amount > 0.0f)
                std::cout << trf("coupler behind car %u broke by the swing: %.2f MN", event.car + 1, event.amount) << std::endl;
            break;
        case simulation::TrainEventKind::coupler_jerk:
            if (car && coupler_jerks_.size() < 256) coupler_jerks_.push_back({.unit = u, .car = event.car, .speed = event.amount});
            break;
        case simulation::TrainEventKind::derailment:
            ++derailments_;
            if (u == 0 && network_game_) {
                // RTS: only the dispatcher puts a train back on the rails.
                message_ = trf("derailed: car %u; the dispatcher puts the train back (removes it from the world and places it again)",
                               event.car + 1);
            } else {
                message_ = u == 0 ? trf("derailed: car %u; Shift+Esc, the Train tab, \"Put on the path start\" puts the train back", event.car + 1)
                                  : trf("derailed: car %u of a cut", event.car + 1);
            }
            break;
        }
    };
    // A broken coupler uncouples there with the cocks open (RTS: "Train
    // damaged"); both parts lose their air and brake.
    hooks.coupler_broke = [this](const std::size_t u, const std::uint32_t cars_before) {
        split(u, cars_before, false, false);
        message_ = trf("train damaged: the coupler behind car %zu broke", static_cast<std::size_t>(cars_before));
    };
    const auto runs = [this] {
        std::vector<simulation::TrainRun*> out;
        out.reserve(units_.size());
        for (auto& unit : units_) out.push_back(&unit);
        return out;
    };
    simulation::step_world(runs, {.dispatcher = *dispatcher_, .signals = signals_, .limits = *limits_, .ask_couplings = structure_by_server()},
                           hooks);
    route_supply_step();
}

// «Ток по маршруту» in single player (testers 2026-12-18; the network game's
// is the server's, 0x4645): the way the dispatcher reserves for a train on a
// path is its route; as it is reserved, its pieces at a station of two kinds
// of current take the train's current (Electrification::supply_route), from
// under the train on. A train without a path sets nothing.
void TrainView::route_supply_step() {
    if (network_game_ || !electrification_) return;
    for (auto& unit : units_) {
        if (!unit.train) continue;
        const auto id = unit.train->id();
        const auto* route = dispatcher_->route(id);
        const auto* progress = dispatcher_->progress(id);
        if (!route || !progress || !progress->on_route || progress->leg >= route->legs.size()) {
            route_supplied_.erase(id);
            continue;
        }
        const auto& leg = route->legs[progress->leg];
        const double back = (std::min)(progress->head, progress->tail);
        auto& done = route_supplied_[id];
        if (done.route != route || done.leg != progress->leg) done = {.route = route, .leg = progress->leg, .to = back};
        if (progress->authority <= done.to) continue;
        const auto changed = electrification_->supply_route(leg, done.to, progress->authority, *unit.train);
        done.to = progress->authority;
        if (!changed.empty())
            std::cout << trf("%s: its path's %zu pieces of track at a station of two kinds of current switched to its engines' current",
                             unit.name.c_str(), changed.size())
                      << '\n';
    }
}

void TrainView::attach_role(Unit& unit) {
    auto& train = *unit.train;
    for (std::size_t i = 0; i < train.cars().size(); ++i) train.set_module(i, nullptr);
    unit.traffic.reset();
    train.set_kinematic(false);
    if (unit.role == Role::ai) {
        // RTS's traffic: no handles, the train one body its controller moves
        // (docs/traffic.md). Track control's AI trains need an engine and
        // take the default speeds; a scenario's have their own.
        const bool engine = std::any_of(train.cars().begin(), train.cars().end(),
                                        [](const simulation::CarState& car) { return car.definition && car.definition->engine; });
        auto settings = unit.traffic_settings ? *unit.traffic_settings : simulation::default_traffic_settings(train, limits_->route_limit());
        if (!unit.traffic_settings) {
            if (unit.tuning.max_speed > 0.0f) settings.max_speed = unit.tuning.max_speed;
            if (unit.tuning.acceleration > 0.0f) settings.acceleration = unit.tuning.acceleration;
            if (unit.tuning.deceleration > 0.0f) settings.deceleration = unit.tuning.deceleration;
        }
        const auto problem = !unit.traffic_settings && !engine ? std::string(tr("no engine")) : settings.problem();
        if (!problem.empty()) {
            std::cout << trf("%s: not traffic: %s", unit.name.c_str(), problem.c_str()) << std::endl;
            unit.role = Role::standing;
            return;
        }
        train.set_asleep(false);
        train.set_kinematic(true);
        unit.traffic = std::make_unique<simulation::TrafficDriver>(std::move(settings));
    } else if (unit.role == Role::driven && &unit == &units_.front()) {
        reattach_driver();
    }
}

TrainView::TrafficTuning TrainView::traffic_tuning(const std::uint64_t id, const bool in_force) const {
    const auto* unit = find_unit(id);
    if (!unit) return {};
    if (!in_force) return unit->tuning;
    if (unit->traffic) {
        const auto& s = unit->traffic->settings();
        return {s.max_speed, s.acceleration, s.braking(), unit->tuning.stop_at_platforms, unit->tuning.platform_wait, unit->tuning.couple};
    }
    const auto s = simulation::default_traffic_settings(*unit->train, limits_->route_limit());
    return {unit->tuning.max_speed > 0.0f ? unit->tuning.max_speed : s.max_speed,
            unit->tuning.acceleration > 0.0f ? unit->tuning.acceleration : s.acceleration,
            unit->tuning.deceleration > 0.0f ? unit->tuning.deceleration : s.braking(), unit->tuning.stop_at_platforms,
            unit->tuning.platform_wait, unit->tuning.couple};
}

void TrainView::set_traffic_tuning(const std::uint64_t id, const TrafficTuning& tuning) {
    auto* unit = find_unit(id);
    if (!unit || unit->traffic_settings) return; // a scenario's train keeps the scenario's
    unit->tuning = tuning;
    if (!unit->traffic) return;
    auto& s = unit->traffic->settings();
    const auto defaults = simulation::default_traffic_settings(*unit->train, limits_->route_limit());
    s.max_speed = tuning.max_speed > 0.0f ? tuning.max_speed : defaults.max_speed;
    s.acceleration = tuning.acceleration > 0.0f ? tuning.acceleration : defaults.acceleration;
    s.deceleration = tuning.deceleration > 0.0f ? tuning.deceleration : defaults.deceleration;
}

TrainView::Unit* TrainView::find_unit(const std::uint64_t id) {
    for (auto& unit : units_) {
        if (unit.train && unit.train->id() == id) return &unit;
    }
    return nullptr;
}

const TrainView::Unit* TrainView::find_unit(const std::uint64_t id) const {
    for (const auto& unit : units_) {
        if (unit.train && unit.train->id() == id) return &unit;
    }
    return nullptr;
}

std::vector<TrainView::InspectedCar> TrainView::inspected_cars(const std::uint64_t train) const {
    std::vector<InspectedCar> result;
    for (const auto& unit : units_) {
        if (!unit.train || unit.train->id() != train) continue;
        for (std::size_t i = 0; i < unit.cars.size(); ++i) {
            const auto& car = unit.cars[i];
            InspectedCar c{.index = i, .shape = car.shape, .engine = car.engine};
            if (car.definition) {
                c.name = car.definition->name;
                c.mass = car.definition->mass;
                c.length = car.definition->length;
                c.width = car.definition->width;
                c.height = car.definition->height;
                if (car.definition->engine) c.library = car.definition->engine->library_module;
            }
            if (c.name.empty()) c.name = car.file;
            c.file = "TRAINS/TRAINSET/" + car.folder + "/" + car.file + (car.engine ? ".eng" : ".wag");
            if (i < unit.current.size()) {
                if (const auto body = body_pose(unit, i, false)) c.transform = body->transform;
            }
            result.push_back(std::move(c));
        }
        break;
    }
    return result;
}

std::vector<TrainView::Summary> TrainView::summaries() const {
    std::vector<Summary> result;
    for (const auto& unit : units_) {
        if (!unit.train) continue;
        result.push_back({.id = unit.train->id(),
                          .name = unit.name,
                          .role = unit.role,
                          .speed = unit.train->speed(),
                          .placed = unit.train->placed(),
                          .cars = unit.cars.size(),
                          .length = unit.train->length(),
                          .target = unit.traffic ? unit.traffic->target_speed() : -1.0f,
                          .derailed = unit.train->derailed(),
                          .asleep = unit.train->asleep(),
                          .live = unit.live && unit.host});
    }
    return result;
}

const simulation::Train* TrainView::train_by_id(const std::uint64_t id) const {
    const auto* unit = find_unit(id);
    return unit ? unit->train.get() : nullptr;
}

std::filesystem::path TrainView::default_consist_folder() {
    // The folder of the first consist the content lists, on disk.
    for (const auto& path : consist_list()) {
        if (const auto virtual_path = core::VirtualPath::parse(path)) {
            // Folder files come back as they are (a consist in a pack is
            // copied to the temporary folder first).
            if (const auto file = vfs_->real_path(*virtual_path, std::filesystem::temp_directory_path() / "openrts")) {
                return file->parent_path();
            }
        }
    }
    return {};
}

const std::vector<std::string>& TrainView::consist_list() {
    if (!consists_listed_) list_consists();
    return consists_;
}

std::string TrainView::assign_path(const std::uint64_t id, simulation::PathPlan plan) {
    if (!find_unit(id)) return "no such train";
    auto route = simulation::build_route(*network_, plan);
    if (!route.ok()) return route.error;
    dispatcher_->assign(id, std::move(plan), std::move(route));
    return {};
}

std::string TrainView::assign_route_path(const std::uint64_t id, const formats::TrainPath& path) {
    std::string error;
    auto plan = simulation::plan_from_path(*network_, path, &error);
    if (!plan) return path.file + ": " + error;
    auto result = assign_path(id, std::move(*plan));
    if (result.empty()) route_path_of_[id] = path.file;
    return result;
}

void TrainView::clear_path(const std::uint64_t id) {
    dispatcher_->clear(id);
}

std::string TrainView::set_role(const std::uint64_t id, const Role role) {
    // Driving a train of his own ends his help.
    if (helping_ && role == Role::driven && id != helping_) stop_helping();
    auto* unit = find_unit(id);
    if (!unit) return "no such train";
    // Another client's train (the network) moves by its owner's packages.
    if (unit->remote) return "another player drives this train";
    if (role == Role::driven) {
        auto index = static_cast<std::size_t>(unit - units_.data());
        const bool was_inside = engineer_.inside();
        // Another train of this program: taken into the DLLs' host beside the
        // one driven now, so that one keeps running (it went cold and its
        // cab dead: testers 2026-11-22, Track control's "Drive" on a train
        // just put down) and the player can go back to it.
        if (legacy_ && index != 0 && !unit->host && !unit->remote) {
            const auto wanted = unit->train->id();
            unit->host = true;
            if (!reconsist_host()) {
                if (auto* again = find_unit(wanted)) again->host = false;
                reconsist_host();
            }
            unit = find_unit(wanted);
            if (!unit) return "no such train";
            index = static_cast<std::size_t>(unit - units_.data());
        }
        const bool host = legacy_ && index != 0 && unit->host;
        if (index != 0) {
            units_.front().role = Role::standing;
            // The one left goes on as RTS's PLAYER type (its DLLs in the host).
            units_.front().live = units_.front().host;
            attach_role(units_.front());
            std::swap(units_.front(), units_[index]);
        }
        units_.front().live = false;
        units_.front().role = Role::driven;
        units_.front().traffic.reset();
        units_.front().train->set_kinematic(false);
        units_.front().train->set_asleep(false);
        if (driver_) {
            driver_->throttle = 0;
            driver_->reverser = 0;
        }
        // A part the host runs: its DLLs go on as they are.
        if (!(host && take_over_host_unit())) reattach_driver();
        follow_id_ = 0;
        consist_ = units_.front().name;
        // He was in a cab: now in the one he drives from.
        if (was_inside && cab_) set_engineer(true);
        return {};
    }
    // Traffic and STATIC run no DLLs (RTS): out of the host, their state parked.
    if (unit->host && unit != &units_.front()) {
        const auto wanted = unit->train->id();
        unit->host = false;
        unit->live = false;
        reconsist_host();
        unit = find_unit(wanted);
        if (!unit) return "no such train";
    }
    unit->role = role;
    attach_role(*unit);
    if (role == Role::ai && unit->role != Role::ai) return "the train has no engine to drive";
    return {};
}

void TrainView::drive_unit(const std::size_t index) {
    if (index < units_.size()) {
        const auto error = set_role(units_[index].train->id(), Role::driven);
        if (!error.empty()) std::fprintf(stderr, "%s\n", trf("drive train %zu: %s", index + 1, error.c_str()).c_str());
    }
}

std::string TrainView::remove(const std::uint64_t id) {
    auto* unit = find_unit(id);
    if (!unit) return "no such train";
    if (unit == &units_.front()) return "make another train the driven one first";
    dispatcher_->clear(id);
    unit->train->vacate();
    const bool host = unit->host;
    retire_sounds(*unit);
    std::vector<std::uint32_t> gone;
    if (!network_game_)
        for (const auto& car : unit->cars) gone.push_back(car.key);
    units_.erase(units_.begin() + (unit - units_.data()));
    release_cars(gone);
    if (host) reconsist_host();
    if (follow_id_ == id) follow_id_ = 0;
    return {};
}

std::string TrainView::uncouple_at(const std::uint64_t id, const std::size_t index) {
    auto* unit = find_unit(id);
    if (!unit) return "no such train";
    // Another player's train (or one the server runs): asked of the game
    // that runs it, as from the car menu (update_car_menu).
    if (network_game_ && unit->remote) {
        if (std::abs(unit->train->speed()) > 0.1) return "stop the train to uncouple";
        if (index == 0 || index >= unit->cars.size()) return "no coupling there";
        car_actions_.push_back({.train = id, .car = index, .coupling = true, .front = true, .item = 1});
        return {};
    }
    unit->train->set_asleep(false);
    unit->still = 0.0f;
    if (std::abs(unit->train->speed()) > 0.1) return "stop the train to uncouple";
    if (index == 0 || index >= unit->cars.size()) return "no coupling there";
    const auto unit_index = static_cast<std::size_t>(unit - units_.data());
    if (!ask_cut(unit_index, index, true, true)) split(unit_index, index, true, true);
    return {};
}

void TrainView::number_cars(Unit& unit) {
    // RTS 0x4EF740: a train put on the track takes the next number of a
    // global counter (bits 18 and up), the record it belongs to (bits 10..17;
    // none in single player: 0, PROBABLE) and each car keeps the UiD of its
    // consist entry (bits 0..9, PROBABLE).
    const auto train = ++numbered_trains_;
    for (auto& car : unit.cars) car.number = (train << 18) | (car.uid & 0x3FFu);
}

void TrainView::collect_car_numbers(std::vector<WorldLabel>& labels, const glm::vec3& eye, const float range) const {
    // F7 (RTS 0x408574): the number on both sides of every car body, as
    // 0x45C54C writes it ("AAAA-BBBB-CCCC"), 2.64-2.8 m from the end of the
    // body that is the shape's rear, at half its height. RTS paints it on the
    // body; here a label on the side that faces the camera.
    if (!placed()) return;
    for (const auto& unit : units_) {
        if (unit.current.empty()) continue;
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size(); ++i) {
            const auto& car = unit.cars[i];
            if (!car.definition || car.number == 0) continue;
            const auto here = pose(unit, i);
            auto along = here.front - here.rear;
            const float span = glm::length(along);
            if (span < 0.01f) continue;
            along /= span;
            if (car.flipped) along = -along; // the shape's forward
            const glm::vec3 centre = (here.front + here.rear) * 0.5f;
            if (glm::distance(centre, eye) > range + car.definition->length) continue;
            const glm::vec3 side = glm::normalize(glm::vec3{along.z, 0.0f, -along.x});
            const float half_width = (std::max)(car.definition->width, 2.0f) * 0.5f;
            const float half_height = (std::max)(car.definition->height, 2.0f) * 0.5f;
            const glm::vec3 spot = centre - along * (car.definition->length * 0.5f - 2.72f) + glm::vec3{0.0f, half_height, 0.0f};
            char text[32];
            std::snprintf(text, sizeof text, "%04u-%04u-%04u", car.number >> 18, (car.number >> 10) & 0xFFu, car.number & 0x3FFu);
            for (const float s : {1.0f, -1.0f}) {
                const auto position = spot + side * (half_width * s);
                const auto towards = eye - position;
                if (glm::dot(side * s, towards) <= 0.0f) continue; // the far side
                const float distance = glm::length(towards);
                if (distance > range) continue;
                // Full up to half the range, then fading out.
                const float fade = std::clamp(2.0f - 2.0f * distance / range, 0.0f, 1.0f);
                const auto alpha = static_cast<std::uint32_t>(fade * 255.0f);
                WorldLabel label{position, text, (alpha << 24) | 0x00f0f0f0u};
                label.hint = true;
                labels.push_back(label);
            }
        }
    }
}

std::string TrainView::consist_layout(const std::string_view consist, ConsistLayout& layout) const {
    Unit unit;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    if (auto error = make_unit(consist, unit, stock); !error.empty()) return error;
    layout = {.name = unit.name, .length = unit.train->length()};
    // Car centres as the train lays them (Train::placements): offsets from
    // the last car's centre.
    const auto& cars = unit.train->cars();
    if (cars.empty()) return "the consist has no cars";
    const double head = cars.front().offset + cars.front().definition->length * 0.5;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const float length = cars[i].definition->length;
        layout.lengths.push_back(length);
        layout.fronts.push_back(head - (cars[i].offset + length * 0.5));
        layout.engines.push_back(cars[i].definition->engine.has_value());
    }
    return {};
}

std::string TrainView::placement_layout(const net::PlacementTrain& train, ConsistLayout& layout) const {
    std::vector<formats::ConsistEntry> entries;
    for (std::size_t i = 0; i < train.cars.size(); ++i) {
        const auto path = net::to_utf8(train.cars[i].file);
        const auto slash = path.find_last_of("\\/");
        const auto dot = path.find_last_of('.');
        if (slash == std::string::npos || dot == std::string::npos || dot < slash) return trf("a car's file: %s", path.c_str());
        formats::ConsistEntry entry;
        entry.folder = path.substr(0, slash);
        entry.name = path.substr(slash + 1, dot - slash - 1);
        entry.engine = core::fold_case(path.substr(dot)) == ".eng";
        entry.uid = static_cast<std::uint32_t>(i);
        entry.flipped = (train.cars[i].flags & 1u) != 0;
        entries.push_back(std::move(entry));
    }
    auto label = net::to_utf8(train.name);
    if (label.empty()) label = train.number ? "№" + std::to_string(train.number) : std::string(tr("train"));
    Unit unit;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    if (auto error = make_unit_from(label, entries, unit, stock); !error.empty()) return error;
    layout = {.name = label, .length = unit.train->length()};
    const auto& cars = unit.train->cars();
    if (cars.empty()) return "the consist has no cars";
    const double head = cars.front().offset + cars.front().definition->length * 0.5;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const float length = cars[i].definition->length;
        layout.lengths.push_back(length);
        layout.fronts.push_back(head - (cars[i].offset + length * 0.5));
        layout.engines.push_back(cars[i].definition->engine.has_value());
    }
    return {};
}

void TrainView::set_unit_start_state(const std::uint64_t id, const int state) {
    if (auto* unit = find_unit(id)) unit->start_state = state;
}

std::string TrainView::spawn(const std::string_view consist, const simulation::TrackLocation& where, const Role role,
                             const std::optional<simulation::TrainCategory> category, const std::optional<int> start_state,
                             const std::uint8_t chocks) {
    const bool first = units_.empty();
    Unit unit;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    if (auto error = make_unit(consist, unit, stock, {.place = &where}); !error.empty()) return error;
    std::string error;
    if (!unit.train->place(*network_, where.node, where.offset, where.forward, &error)) return error;
    unit.category = category;
    unit.start_state = start_state;
    // Cold: no air anywhere, the main reservoirs too (the compressors and
    // the valve fill it once the engine is brought to life).
    if (start_state && *start_state == 0) {
        for (std::size_t i = 0; i < unit.train->cars().size(); ++i) unit.train->set_air(i, {});
    }
    for (auto& definition : stock) stock_.push_back(std::move(definition));
    number_cars(unit);
    unit.name += " #" + std::to_string(++spawned_);
    unit.role = role == Role::driven ? Role::standing : role;
    unit.settle();
    // A consist put down to stand is STATIC from the start (RTS's static
    // consists do not roll away).
    if (unit.role == Role::standing) unit.train->set_asleep(true);
    units_.push_back(std::move(unit));
    attach_role(units_.back());
    if (chocks != 0) (void)set_train_chocks(units_.back().train->id(), chocks);
    // Standing, put down as RTS's PLAYER type: its DLLs run from now.
    if (units_.back().role == Role::standing && !first) (void)set_live(units_.back().train->id(), true);
    // Without a train of the player's own (the menu's "no train"), the first
    // one put on the route becomes theirs. The camera stays the free one it
    // was put down from: following it from behind (the default with no start
    // view) left it unable to move, only to turn (testers, 2026-11-18).
    if (first) {
        follow_ = false;
        return set_role(units_.front().train->id(), Role::driven);
    }
    return {};
}

// rts1.exe 0x50D3B4's inputs per diesel exhaust: what a DLL sets in its
// ExhaustContr, else the .eng's values at the engine's load: the throttle of
// the player's train without a DLL, idling (0.1) for the others (0x50B430,
// 0x424488: AI trains run it by their pull, here kept at idle).
void TrainView::collect_snow_dust(std::vector<ExhaustSource>& out, const float cover, const int level, const glm::vec3& eye) const {
    if (cover < 0.05f || level <= 0) return;
    const float reach = level >= 2 ? 350.0f : 150.0f;
    for (const auto& unit : units_) {
        if (!unit.train) continue;
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            const auto& state = states[i];
            const float speed = std::fabs(state.velocity);
            // From some 10 km/h, fully from some 70.
            if (speed < 3.0f || !state.definition) continue;
            const auto body = body_pose(unit, i, false);
            if (!body) continue;
            const glm::vec3 middle{body->transform[3]};
            if (glm::length(middle - eye) > reach + state.definition->length) continue;
            const glm::vec3 along = glm::normalize(glm::vec3{body->transform[2]});
            const glm::vec3 velocity = along * (state.velocity * (state.flipped ? -1.0f : 1.0f));
            const float strength = std::clamp((speed - 3.0f) / 17.0f, 0.0f, 1.0f) * std::clamp(cover, 0.0f, 1.0f);
            for (std::size_t b = 0; b < 2; ++b) {
                const float z = (b == 0 ? 1.0f : -1.0f) * 0.3f * state.definition->length;
                ExhaustSource source;
                source.key = (static_cast<std::uint64_t>(unit.train->id()) << 32) | (static_cast<std::uint64_t>(i) << 8) | (0xE0u + b);
                source.position = glm::vec3{body->transform * glm::vec4{0.0f, 0.3f, z, 1.0f}};
                // Up and a little back: the snow left behind the bogie.
                const glm::vec3 back = speed > 0.0f ? -glm::normalize(velocity) : glm::vec3{0.0f};
                source.direction = (glm::vec3{0.0f, 1.0f, 0.0f} + back * 0.5f) * 0.12f;
                source.velocity = velocity * 0.35f;
                source.acceleration = 0.0f;
                source.nozzle = 0.5f;
                source.rate = (level >= 2 ? 4.0f : 2.0f) * (0.3f + 0.7f * strength);
                source.magnitude = 1.0f + 1.0f * strength;
                source.dispersion = 0.8f;
                source.mass = 5.0f;
                const auto alpha = static_cast<std::uint32_t>(std::clamp(25.0f + 70.0f * strength, 0.0f, 255.0f));
                source.colour = (alpha << 24) | 0x00FFFFFFu;
                source.brightness = 1.6f;
                source.life = 1.0f + 0.8f * strength;
                out.push_back(std::move(source));
            }
        }
    }
}

void TrainView::collect_exhausts(std::vector<ExhaustSource>& out) const {
    for (std::size_t u = 0; u < units_.size(); ++u) {
        const auto& unit = units_[u];
        if (!unit.train || unit.current.empty()) continue;
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i) {
            const auto& car = unit.cars[i];
            const auto* engine = car.definition && car.definition->engine ? &*car.definition->engine : nullptr;
            if (!engine || engine->kind != formats::EngineKind::diesel || engine->exhausts.empty()) continue;
            const auto body = body_pose(unit, i);
            if (!body) continue;
            const auto* out_state = dll_output(u, i);
            float load = 0.1f;
            if (u == 0 && unit.role == Role::driven && !legacy_ && driver_ && driver_->notches > 0) {
                load = static_cast<float>(driver_->throttle) / static_cast<float>(driver_->notches);
            } else if (unit.traffic) {
                load = unit.traffic->throttle(); // RTS: traffic diesels by its seeming throttle
            } else if (unit.remote_traffic) {
                load = unit.remote_throttle; // the server's TRAFFIC train, worked out here
            }
            const auto& state = states[i];
            const glm::vec3 along = glm::normalize(glm::vec3{body->transform[2]});
            for (std::size_t k = 0; k < engine->exhausts.size(); ++k) {
                const auto& exhaust = engine->exhausts[k];
                ExhaustSource source;
                source.key = (static_cast<std::uint64_t>(unit.train->id()) << 32) | (static_cast<std::uint64_t>(i) << 8) | k;
                source.position = glm::vec3{body->transform * glm::vec4{exhaust.position[0], exhaust.position[1], exhaust.position[2], 1.0f}};
                source.direction = glm::vec3{body->transform * glm::vec4{exhaust.direction[0], exhaust.direction[1], exhaust.direction[2], 0.0f}};
                // CarState::velocity is towards the train front; the body's +z the car's own front.
                source.velocity = along * (state.velocity * (state.flipped ? -1.0f : 1.0f));
                source.acceleration = state.acceleration;
                source.nozzle = exhaust.size;
                source.colour = exhaust.colour;
                source.mass = exhaust.mass;
                if (out_state && k < out_state->exhausts.size()) {
                    const auto& dll = out_state->exhausts[k];
                    source.rate = dll.rate;
                    source.magnitude = dll.magnitude;
                    source.dispersion = dll.dispersion;
                    source.mass = dll.mass;
                    source.colour = dll.colour;
                } else {
                    const auto mix = [load](const std::array<float, 2>& range) {
                        return load <= 0.11f ? range[0] * load * 10.0f : range[0] + (range[1] - range[0]) * load;
                    };
                    source.rate = mix(exhaust.rate);
                    source.magnitude = mix(exhaust.magnitude);
                    source.dispersion = exhaust.dispersion;
                }
                if (!exhaust.texture.empty()) {
                    if (const auto folder = core::VirtualPath::parse("TRAINS/TRAINSET/" + car.folder)) {
                        if (auto file = folder->resolve(exhaust.texture)) source.texture = *file;
                    }
                }
                if (source.texture.empty()) source.texture = *core::VirtualPath::parse("GLOBAL/TEXTURES/t_diesel_smoke.ace");
                out.push_back(std::move(source));
            }
        }
        // Wooden shoes smouldering or alight smoke at their bogie (about
        // 0.3 of the car's length from its middle, at the wheels' height).
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i) {
            const auto& state = states[i];
            for (std::size_t b = 0; b < 2; ++b) {
                const auto& shoe = state.shoe_state[b];
                const bool smoulders = unit.train->brake_shoe(i, b) == formats::BrakeShoe::wood && shoe.heat >= simulation::wood_smoulders && shoe.wear < 1.0f;
                if (!shoe.burning && !smoulders) continue;
                const auto body = body_pose(unit, i);
                if (!body || !state.definition) continue;
                const float z = (b == 0 ? 1.0f : -1.0f) * 0.3f * state.definition->length;
                const glm::vec3 along = glm::normalize(glm::vec3{body->transform[2]});
                ExhaustSource source;
                source.key = (static_cast<std::uint64_t>(unit.train->id()) << 32) | (static_cast<std::uint64_t>(i) << 8) | (0xF0u + b);
                source.position = glm::vec3{body->transform * glm::vec4{0.0f, 0.7f, z, 1.0f}};
                source.direction = glm::vec3{body->transform * glm::vec4{0.0f, 1.0f, 0.0f, 0.0f}};
                source.velocity = along * (state.velocity * (state.flipped ? -1.0f : 1.0f));
                source.acceleration = state.acceleration;
                source.nozzle = 0.3f;
                source.rate = shoe.burning ? 12.0f : 4.0f;
                source.magnitude = shoe.burning ? 2.0f : 1.0f;
                source.dispersion = 0.6f;
                source.mass = 0.5f;
                source.colour = shoe.burning ? 0xD0302820u : 0x90B0B0B0u;
                source.texture = *core::VirtualPath::parse("GLOBAL/TEXTURES/t_diesel_smoke.ace");
                out.push_back(std::move(source));
            }
        }
    }
}

namespace {

// The brakes' presets (TrainView::BrakeSet): RTS's model as RTS has it; the
// realistic air with openRTS's valve over Brakes.dll, the model's gauges,
// the weather's rails, the brake force at most real stock's and the
// distributors' stability.
// The realistic set has brakes in service (condition 6, testers'
// proposal); RTS's has no wear.
constexpr TrainView::BrakeSet rts_brakes{.realistic = false, .dll_air = 0, .gauges = false, .rails = 0, .limit = false, .stability = false,
                                         .condition = 0, .pressing = 100};
constexpr TrainView::BrakeSet real_brakes{.realistic = true, .dll_air = 2, .gauges = true, .rails = 1, .limit = true, .stability = true,
                                          .condition = 6, .pressing = 100};

[[nodiscard]] std::string brake_set_code(const TrainView::BrakeSet& s) {
    return std::to_string(s.realistic ? 1 : 0) + ',' + std::to_string(s.dll_air) + ',' + std::to_string(s.gauges ? 1 : 0) + ',' +
           std::to_string(s.rails) + ',' + std::to_string(s.limit ? 1 : 0) + ',' + std::to_string(s.stability ? 1 : 0) + ',' +
           std::to_string(s.condition) + ',' + std::to_string(s.pressing);
}

// Six figures (before the condition and pressing, 2026-11-18) or eight.
[[nodiscard]] std::optional<TrainView::BrakeSet> brake_set_from(const std::string& code) {
    int v[8]{0, 0, 0, 0, 0, 0, 0, 100};
    std::istringstream fields(code);
    char comma = ',';
    int read = 0;
    for (int k = 0; k < 8; ++k) {
        if (k > 0 && !(fields >> comma)) break;
        if (comma != ',' || !(fields >> v[k])) return std::nullopt;
        ++read;
    }
    if (read != 6 && read != 8) return std::nullopt;
    return TrainView::BrakeSet{.realistic = v[0] != 0, .dll_air = std::clamp(v[1], 0, 2), .gauges = v[2] != 0,
                               .rails = std::clamp(v[3], 0, 6), .limit = v[4] != 0, .stability = v[5] != 0,
                               .condition = std::clamp(v[6], 0, 10), .pressing = std::clamp(v[7], 50, 150)};
}

} // namespace

TrainView::BrakeSet TrainView::brake_set() const noexcept {
    return {.realistic = realistic_air_, .dll_air = dll_air_, .gauges = gauges_air_, .rails = rails_, .limit = limit_brake_force_,
            .stability = distributor_stability_, .condition = brake_condition_, .pressing = brake_pressing_};
}

void TrainView::apply_brake_set(const BrakeSet& set) {
    // The realistic air is the only model: the preset's flag only marks it.
    realistic_air_ = true;
    dll_air_ = set.dll_air;
    dll_air_loaded_ = true;
    remember("dll_air", std::to_string(dll_air_));
    if (legacy_) legacy_->set_air(static_cast<trainplugin::DllAir>(dll_air_));
    gauges_air_ = set.gauges;
    gauges_air_loaded_ = true;
    remember("gauges_openrts_air", gauges_air_ ? "1" : "0");
    rails_ = set.rails;
    limit_brake_force_ = set.limit;
    rails_loaded_ = true;
    remember("rails", std::to_string(rails_));
    remember("limit_brake_force", limit_brake_force_ ? "1" : "0");
    distributor_stability_ = set.stability;
    distributor_stability_loaded_ = true;
    remember("distributor_stability", distributor_stability_ ? "1" : "0");
    for (auto& unit : units_)
        if (unit.train) unit.train->set_distributor_stability(distributor_stability_);
    brake_condition_ = set.condition;
    brake_pressing_ = set.pressing;
    remember("brake_condition", std::to_string(brake_condition_));
    remember("brake_pressing", std::to_string(brake_pressing_));
}

void TrainView::set_brake_settings(const BrakeSettings& s) {
    // The scene's start: the preset's fields before the first train exists,
    // so its consist is made and attached as the settings say (the Train
    // window's own section changes nothing at load).
    realistic_air_ = true;
    realistic_air_loaded_ = true;
    dll_air_ = std::clamp(s.dll_air, 0, 2);
    dll_air_loaded_ = true;
    gauges_air_ = s.gauges;
    gauges_air_loaded_ = true;
    rails_ = std::clamp(s.rails, 0, 6);
    rails_loaded_ = true;
    limit_brake_force_ = s.limit;
    distributor_stability_ = s.stability;
    distributor_stability_loaded_ = true;
    brake_condition_ = std::clamp(s.condition, 0, 10);
    brake_pressing_ = std::clamp(s.pressing, 50, 150);
    own_brakes_ = std::clamp(s.own_brakes, 0, 1);
    brake_numbers_ = std::clamp(s.brake_numbers, 0, 1);
    own_klub_ = std::clamp(s.own_klub, 0, 1);
    no_brakes_dll_ = s.no_brakes_dll;
    klub_objects_ = s.klub_objects;
    klub_map_ = s.klub_map;
    own_brakes_loaded_ = true;
}

void TrainView::snow_dust_emitters(std::vector<renderer::SnowDustEmitter>& out, const float cover, const int level, const glm::vec3& eye) const {
    if (cover < 0.05f || level <= 0) return;
    const float reach = level >= 2 ? 350.0f : 150.0f;
    for (const auto& unit : units_) {
        if (!unit.train || unit.current.empty()) continue;
        const auto& states = unit.train->cars();
        // The car that leads by the motion: the one furthest along it.
        std::optional<renderer::SnowDustEmitter> plough;
        float ahead_most = -std::numeric_limits<float>::infinity();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i) {
            const auto& state = states[i];
            const float speed = std::fabs(state.velocity);
            // From some 10 km/h, fully from some 70.
            if (speed < 3.0f || !state.definition) continue;
            const auto body = body_pose(unit, i, false);
            if (!body) continue;
            const glm::vec3 middle{body->transform[3]};
            if (glm::length(middle - eye) > reach + state.definition->length) continue;
            const glm::vec3 along = glm::normalize(glm::vec3{body->transform[2]});
            const glm::vec3 velocity = along * (state.velocity * (state.flipped ? -1.0f : 1.0f));
            const glm::vec3 heading = glm::normalize(velocity);
            glm::vec3 across{body->transform[0]};
            across = glm::length(across) > 1e-4f ? glm::normalize(across) : glm::vec3{1.0f, 0.0f, 0.0f};
            const float strength = std::clamp((speed - 3.0f) / 17.0f, 0.0f, 1.0f) * std::clamp(cover, 0.0f, 1.0f);
            const auto key = (static_cast<std::uint64_t>(unit.train->id()) << 32) | (static_cast<std::uint64_t>(i) << 8);
            for (std::size_t b = 0; b < 2; ++b) {
                const float z = (b == 0 ? 1.0f : -1.0f) * 0.3f * state.definition->length;
                out.push_back({.key = key | (0xE0u + b),
                               .position = glm::vec3{body->transform * glm::vec4{0.0f, 0.0f, z, 1.0f}},
                               .velocity = velocity,
                               .across = across,
                               .strength = strength});
            }
            // Its front along the motion: the snow ploughed aside there.
            const float front = glm::dot(middle, heading) + 0.5f * state.definition->length;
            if (front > ahead_most) {
                ahead_most = front;
                plough = renderer::SnowDustEmitter{.key = key | 0xEFu,
                                                   .position = middle + heading * (0.5f * state.definition->length + 0.3f),
                                                   .velocity = velocity,
                                                   .across = across,
                                                   .strength = strength,
                                                   .plough = true};
            }
        }
        if (plough) out.push_back(*plough);
    }
    std::sort(out.begin(), out.end(), [&](const auto& a, const auto& b) { return glm::length(a.position - eye) < glm::length(b.position - eye); });
}

void TrainView::apply_brake_settings(const BrakeSettings& s) {
    // The realistic air is the only model: the flag only marks it.
    realistic_air_ = true;
    realistic_air_loaded_ = true;
    dll_air_ = s.dll_air;
    dll_air_loaded_ = true;
    gauges_air_ = s.gauges;
    gauges_air_loaded_ = true;
    rails_ = s.rails;
    limit_brake_force_ = s.limit;
    rails_loaded_ = true;
    distributor_stability_ = s.stability;
    distributor_stability_loaded_ = true;
    brake_condition_ = s.condition;
    brake_pressing_ = s.pressing;
    own_brakes_ = s.own_brakes;
    brake_numbers_ = s.brake_numbers;
    own_klub_ = s.own_klub;
    no_brakes_dll_ = s.no_brakes_dll;
    klub_objects_ = s.klub_objects;
    klub_map_ = s.klub_map;
    simulation::ek_switch_limits() = s.ek_switches;
    simulation::overcharge_removal_seconds() = static_cast<float>(s.overcharge_seconds);
    freight_auto_mode_ = s.freight_auto_mode;
    physical_air_ = s.physical_air;
    dll_64_ = s.dll_64;
    own_savpe_ = s.own_savpe;
    trainplugin::LegacyConsist::set_own_savpe(own_savpe_ == 1);
    own_couplers_ = s.own_couplers;
    passenger_gear_ = s.passenger_gear;
    derailment_ = s.derailment && !no_derail_run_;
    derailment_loaded_ = true;
    for (auto& unit : units_) {
        if (!unit.train) continue;
        unit.train->set_coupler_model(own_couplers_ == 1 ? simulation::CouplerModel::openrts : simulation::CouplerModel::rts);
        unit.train->set_passenger_draft_gear(passenger_draft_gear(passenger_gear_));
    }
    trainplugin::LegacyConsist::set_prefer_64bit_dlls(dll_64_);
    own_brakes_loaded_ = true;
    if (legacy_) legacy_->set_air(static_cast<trainplugin::DllAir>(dll_air_));
    for (auto& unit : units_) {
        if (!unit.train) continue;
        unit.train->set_distributor_stability(distributor_stability_);
        unit.train->set_freight_auto_mode(freight_auto_mode_ && realistic_air_);
        unit.train->set_physical_air(physical_air_ && realistic_air_);
        unit.train->set_derailment(derailment_now());
    }
    load_brake_choices();
}

bool TrainView::derailment_choice() const {
    if (!derailment_loaded_) {
        derailment_loaded_ = true;
        derailment_ = remembered("derailment").value_or("1") != "0";
    }
    return derailment_;
}

// Every train of a single player's world (the driven one, its cuts, Track
// control's, the scenario's traffic) as the player chose; a network game's
// on, as before the setting: the server decides for the trains it runs
// (ServerOptions::derailment), and a client running its own train
// (--client-runs-trains) has no word from it, so derails as RTS.
bool TrainView::derailment_now() const { return network_game_ || derailment_choice(); }

void TrainView::take_brake_settings(const BrakeSettings& settings) {
    load_brake_choices();
    apply_brake_settings(settings);
    if (legacy_) {
        legacy_->set_own_klub(own_klub_ == 1);
        legacy_->set_own_brakes(own_brakes_ == 1, brake_numbers_ == 1);
    }
}

BrakeSettingsStatus TrainView::brake_settings_status() {
    BrakeSettingsStatus out;
    out.network = network_game_;
    switch (rails_now()) {
    case simulation::RailCondition::dry: out.rails = tr("now dry"); break;
    case simulation::RailCondition::wet: out.rails = tr("now wet"); break;
    case simulation::RailCondition::snow: out.rails = tr("now snow"); break;
    case simulation::RailCondition::ice: out.rails = tr("now ice"); break;
    case simulation::RailCondition::leaves: out.rails = tr("now leaves"); break;
    default: break;
    }
    if (units_.empty() || !units_.front().train) return out;
    const auto& train = *units_.front().train;
    if (realistic_air_ && brake_condition_ != 0 && !train.cars().empty()) {
        float leak = 0.0f, slow = 9.0f, fast = 0.0f;
        for (const auto& car : train.cars()) {
            leak += car.wear.pipe_leak;
            slow = (std::min)(slow, car.wear.pace);
            fast = (std::max)(fast, car.wear.pace);
        }
        out.condition = trf("this train: the pipe leaks %.2f atm/min, the distributors' pace %.0f-%.0f %%",
                            leak / static_cast<float>(train.cars().size()), slow * 100.0f, fast * 100.0f);
    }
    // openRTS's couplers: the СА-3 pairs' play the same condition gave.
    if (brake_condition_ != 0 && train.cars().size() > 1 && train.settings().coupler_model == simulation::CouplerModel::openrts &&
        train.draft_gears_everywhere()) {
        float least = 1.0f, most = 0.0f;
        for (std::size_t i = 0; i + 1 < train.cars().size(); ++i) {
            least = (std::min)(least, train.cars()[i].coupler_slack);
            most = (std::max)(most, train.cars()[i].coupler_slack);
        }
        const auto play = trf("the couplers' play %.0f-%.0f mm", least * 1000.0f, most * 1000.0f);
        out.condition = out.condition.empty() ? play : out.condition + "; " + play;
    }
    if (realistic_air_) out.pressing = trf("this train: %.0f tf per 100 tf of weight", train.brake_pressing());
    if (klub_map_) {
        const auto* map = electronic_map();
        out.map = !map          ? tr("the map is being made")
                  : map->empty() ? tr("the route database has no station tracks")
                                 : trf("%zu station tracks", map->tracks().size());
    }
    // The driven locomotive: whose brakes and КЛУБ, and Brakes.dll.
    if (units_.front().role != Role::driven || !legacy_) return out;
    const auto car = driven_car();
    if (car == SIZE_MAX || car >= train.cars().size() || !train.cars()[car].definition || !train.cars()[car].definition->engine) return out;
    const auto& engine = *train.cars()[car].definition->engine;
    const auto parameters = brakes_parameters_of(engine);
    if (!parameters.present) return out;
    // Brakes.dll, loaded, may limit a train by its own rules (testers
    // 2026-11-24, the ЭР9ПК and the ЧС7 with openRTS's brakes chosen).
    const char* launcher = tr(" While Brakes.dll is loaded, it may limit the train by its own rules, not openRTS's.");
    if (!realistic_air_ || dll_air_ == 0) {
        out.train = std::string(tr("RTS's air and Brakes.dll.")) + launcher;
        return out;
    }
    // DEFBRAKE.json: the content keeps Brakes.dll's brakes whatever the player chose.
    std::string text = own_brakes_ == 1 && parameters.understood() && !engine.default_brakes ? tr("openRTS's brakes")
                                                                                             : tr("Brakes.dll's brakes");
    text += ", ";
    const auto reason = trainplugin::brakes_dll_kept_reason(engine);
    // Its КЛУБ: openRTS's when working or Brakes.dll gone; Brakes.dll's on
    // a locomotive with two cabs (LegacyConsist: openRTS's in one cab only).
    const auto klub = trainplugin::klub_parameters(engine);
    const bool stubbed = legacy_->without_brakes_dll() > 0 && reason.empty();
    if (klub.present) {
        const bool ours = own_klub_ == 1 && (legacy_->klub_cars() > 0 || stubbed || klub.cabs.size() < 2);
        text += ours ? tr("openRTS's КЛУБ") : tr("Brakes.dll's КЛУБ");
    } else {
        text += tr("no КЛУБ");
    }
    if (no_brakes_dll_ && own_brakes_ == 1 && own_klub_ == 1) {
        text += "; ";
        if (reason.empty()) {
            text += stubbed ? tr("Brakes.dll is not loaded.") : tr("Brakes.dll goes with the next train.");
        } else {
            const char* why = reason == "no КЛУБ"                ? tr("the locomotive has no КЛУБ")
                              : reason == "speed recorder"       ? tr("its speed recorder is still Brakes.dll's")
                              : reason == "КПД-3"                ? tr("its КПД-3 is still Brakes.dll's")
                              : reason == "МУ"                   ? tr("its МУ blocks are still Brakes.dll's")
                              : reason == "content: default brakes" ? tr("the content asks for Brakes.dll's brakes")
                                                                   : nullptr;
            text += why ? trf("Brakes.dll stays: %s.", why) : trf("Brakes.dll stays: a brake device openRTS does not have yet (%s).", reason.c_str());
        }
    } else {
        text += ".";
    }
    if (!stubbed) text += launcher;
    if (engine.no_epk) {
        text += engine.default_brakes && parameters.present ? tr(" No ЭПК in openRTS; Brakes.dll's ЭПК stays.")
                                                            : tr(" No ЭПК (content marker).");
    }
    out.train = text;
    return out;
}

std::filesystem::path TrainView::situation_folder() const {
    return user_data_directory() / "situations" / std::string(route_.filename());
}

std::vector<std::string> TrainView::situations() const {
    std::vector<std::string> names;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(situation_folder(), error)) {
        if (entry.path().extension() != ".situation") continue;
        const auto stem = entry.path().stem().u8string();
        names.emplace_back(stem.begin(), stem.end());
    }
    std::sort(names.begin(), names.end());
    return names;
}

namespace {

[[nodiscard]] const char* role_key(const TrainView::Role role) {
    return role == TrainView::Role::driven ? "driven" : role == TrainView::Role::ai ? "ai" : "standing";
}

[[nodiscard]] std::string clean_file_name(const std::string& name) {
    std::string clean;
    for (const char c : name) clean += (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') ? '_' : c;
    return clean;
}

} // namespace

// A text file: a [train] section per train, front first; `front` is its
// front end on the track network (node, offset, facing), `car` a car as a
// consist entry (folder, file, engine, flipped, UiD), front to back.
std::string TrainView::save_situation(const std::string& name) const {
    const auto clean = clean_file_name(name);
    if (clean.empty()) return tr("give the situation a name");
    if (units_.empty()) return tr("there are no trains to save");
    std::error_code fs_error;
    std::filesystem::create_directories(situation_folder(), fs_error);
    const auto file = situation_folder() / std::filesystem::path(std::u8string(clean.begin(), clean.end())).replace_extension(".situation");
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    if (!output) return "cannot write " + core::path_text(file);
    output << "# openRTS situation: the trains on the route as they stood\n";
    output << "version=1\nroute=" << route_.filename() << '\n';
    std::size_t saved = 0;
    for (const auto& unit : units_) {
        const auto front = unit.train ? unit.train->front_end() : std::nullopt;
        if (!front) continue;
        output << "\n[train]\nname=" << unit.name << "\nrole=" << role_key(unit.role) << "\nfront=" << front->node() << ' '
               << std::setprecision(17) << front->offset() << ' ' << (front->forward() ? 1 : 0) << '\n';
        if (!unit.tuning.empty())
            output << "traffic=" << unit.tuning.max_speed << ' ' << unit.tuning.acceleration << ' ' << unit.tuning.deceleration << ' '
                << (unit.tuning.stop_at_platforms ? 1 : 0) << ' ' << unit.tuning.platform_wait << ' ' << (unit.tuning.couple ? 1 : 0) << '\n';
        const auto& states = unit.train->cars();
        for (std::size_t k = 0; k < unit.cars.size(); ++k) {
            const auto& car = unit.cars[k];
            output << "car=" << car.folder << '\t' << car.file << '\t' << (car.engine ? 1 : 0) << '\t' << (car.flipped ? 1 : 0) << '\t'
                   << car.uid;
            // The bogies' brake shoes (the consist's ORTSBrakeShoes).
            if (k < states.size()) {
                output << '\t' << formats::brake_shoe_name(states[k].shoes[0]) << ',' << formats::brake_shoe_name(states[k].shoes[1]);
            }
            output << '\n';
        }
        ++saved;
    }
    if (!output) return "cannot write " + core::path_text(file);
    if (saved == 0) return tr("there are no trains on the track to save");
    return {};
}

namespace {

[[nodiscard]] std::string base64_encode(const std::vector<std::uint8_t>& data) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16) | (i + 1 < data.size() ? data[i + 1] << 8 : 0)
                                | (i + 2 < data.size() ? data[i + 2] : 0);
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += i + 1 < data.size() ? table[(n >> 6) & 63] : '=';
        out += i + 2 < data.size() ? table[n & 63] : '=';
    }
    return out;
}

[[nodiscard]] std::vector<std::uint8_t> base64_decode(const std::string_view text) {
    const auto value = [](const char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    std::uint32_t bits = 0;
    int count = 0;
    for (const char c : text) {
        const int v = value(c);
        if (v < 0) continue;
        bits = (bits << 6) | static_cast<std::uint32_t>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<std::uint8_t>((bits >> count) & 0xFF));
        }
    }
    return out;
}

} // namespace

namespace {
// Defined with the scenario's traffic below.
[[nodiscard]] std::uint32_t block_key(std::uint32_t service, std::int32_t point);
} // namespace

// The [trains] part of a saved game: per train its situation lines (name,
// role, front, the cars with their keys), its scenario and path lines, and
// its running state as "state=" lines; then the DLLs' states and the
// engineer.
std::string TrainView::save_game() const {
    std::ostringstream out;
    out << std::setprecision(17);
    for (const auto& unit : units_) {
        if (unit.remote || !unit.train) continue;
        const auto front = unit.train->front_end();
        if (!front) continue;
        out << "[train]\nname=" << unit.name << "\nrole=" << role_key(unit.role) << "\nfront=" << front->node() << ' ' << front->offset()
            << ' ' << (front->forward() ? 1 : 0) << '\n';
        if (!unit.tuning.empty())
            out << "traffic=" << unit.tuning.max_speed << ' ' << unit.tuning.acceleration << ' ' << unit.tuning.deceleration << ' '
                << (unit.tuning.stop_at_platforms ? 1 : 0) << ' ' << unit.tuning.platform_wait << ' ' << (unit.tuning.couple ? 1 : 0) << '\n';
        const auto& states = unit.train->cars();
        for (std::size_t k = 0; k < unit.cars.size(); ++k) {
            const auto& car = unit.cars[k];
            out << "car=" << car.folder << '\t' << car.file << '\t' << (car.engine ? 1 : 0) << '\t' << (car.flipped ? 1 : 0) << '\t'
                << car.uid << '\t';
            if (k < states.size()) out << formats::brake_shoe_name(states[k].shoes[0]) << ',' << formats::brake_shoe_name(states[k].shoes[1]);
            out << '\t' << car.key << '\n';
        }
        // Cargo loaded at pickups: car, kind, area, volume, mass, count,
        // place and size, then the object's id (cargo_view.hpp).
        for (std::size_t k = 0; k < unit.cars.size(); ++k) {
            const auto& car = unit.cars[k];
            if (!car.cargo) continue;
            for (const auto& load : car.cargo->loads()) {
                out << "cargo=" << k << ' ' << load.cargo << ' ' << load.area << ' ' << load.volume << ' ' << load.mass << ' ' << load.count;
                for (const float v : load.position) out << ' ' << v;
                for (const float v : load.extent) out << ' ' << v;
                out << ' ' << load.object << '\n';
            }
        }
        if (unit.activity_id) out << "service=" << unit.activity_id->first << ' ' << unit.activity_id->second << '\n';
        out << "traffic=" << (unit.scenario_traffic ? 1 : 0) << ' ' << (unit.remove_at_end ? 1 : 0) << ' ' << (unit.force_removal ? 1 : 0)
            << ' ' << (unit.remove_time ? std::to_string(*unit.remove_time) : std::string("-")) << ' ' << unit.wait_here << ' '
            << unit.wait_left << '\n';
        const auto id = unit.train->id();
        if (const auto* progress = dispatcher_->progress(id); progress && dispatcher_->route(id)) {
            const auto path = route_path_of_.find(id);
            out << "route=" << progress->leg << ' ' << progress->next_mark << '\n';
            if (path != route_path_of_.end() && !unit.activity_id) out << "path=" << path->second << '\n';
        }
        simulation::StateWriter state;
        unit.train->save_state(state);
        std::istringstream lines(state.text());
        for (std::string line; std::getline(lines, line);) out << "state=" << line << '\n';
    }
    if (legacy_) {
        std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> dlls;
        if (legacy_->save_state(dlls)) {
            out << "[dll]\n";
            for (const auto& [key, bytes] : dlls) out << "car=" << key << ' ' << base64_encode(bytes) << '\n';
        }
    }
    out << "[engineer]\nin_cab=" << (engineer_.inside() && engineer_car_ == cab_car_ ? 1 : 0) << '\n';
    // The САВПЭ's train, its timetable taken again on loading (the
    // timetables themselves are kept in the user's folder; testers 2026-12-21).
    if (savpe_timetable_) out << "savpe_train=" << savpe_timetable_->number << '\n';
    // His place: the cab's car, seated or standing, the chair, the feet (cab
    // space) and the head's turn.
    if (engineer_.inside() && engineer_car_ == cab_car_ && cab_car_ != SIZE_MAX) {
        const auto spot = engineer_.spot();
        out << "spot=" << cab_car_ << ' ' << (spot.seated ? 1 : 0) << ' ' << spot.chair << ' ' << spot.feet.x << ' ' << spot.feet.y << ' '
            << spot.feet.z << ' ' << spot.look_yaw << ' ' << spot.look_pitch << '\n';
    }
    if (activity_) {
        // The scenario's traffic: which services started (or were given
        // up), which are held, and the block points' states.
        out << "[scenario]\n";
        for (std::size_t i = 0; i < traffic_plans_.size(); ++i)
            out << "plan=" << i << ' ' << (traffic_plans_[i].started ? 1 : 0) << ' ' << (traffic_plans_[i].waiting ? 1 : 0) << '\n';
        for (const auto service : services_held_) out << "held=" << service << '\n';
        for (std::size_t i = 0; i < activity_block_list_.size(); ++i) {
            const auto& block = activity_block_list_[i];
            const auto key = block_key(block.service, block.point->id);
            out << "block=" << i << ' ' << (block.released ? 1 : 0) << ' ' << (dispatcher_->block_enabled(key) ? 1 : 0) << '\n';
        }
    }
    return out.str();
}

std::string TrainView::load_game(const std::string& text, const bool none_allowed) {
    std::vector<PlacedTrain> trains;
    std::vector<SavedTrain> extras;
    std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> dlls;
    std::set<std::uint32_t> held;
    bool in_cab = false;
    std::optional<std::pair<std::size_t, Engineer::Spot>> engineer_spot;
    std::optional<std::uint32_t> savpe_train;
    std::string section;
    std::istringstream input(text);
    for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with('[')) {
            section = line;
            if (section == "[train]") {
                trains.emplace_back();
                extras.emplace_back();
            }
            continue;
        }
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        const auto key = line.substr(0, equals);
        const auto value = line.substr(equals + 1);
        if (section == "[dll]" && key == "car") {
            const auto space = value.find(' ');
            if (space == std::string::npos) continue;
            dlls.emplace_back(static_cast<std::uint32_t>(std::strtoul(value.substr(0, space).c_str(), nullptr, 10)),
                              base64_decode(std::string_view(value).substr(space + 1)));
            continue;
        }
        if (section == "[engineer]" && key == "in_cab") {
            in_cab = value == "1";
            continue;
        }
        if (section == "[engineer]" && key == "savpe_train") {
            if (const auto number = std::strtoul(value.c_str(), nullptr, 10); number > 0) savpe_train = static_cast<std::uint32_t>(number);
            continue;
        }
        if (section == "[engineer]" && key == "spot") {
            std::istringstream fields(value);
            std::size_t car{};
            int seated = 1;
            Engineer::Spot spot;
            if (fields >> car >> seated >> spot.chair >> spot.feet.x >> spot.feet.y >> spot.feet.z >> spot.look_yaw >> spot.look_pitch) {
                spot.seated = seated != 0;
                engineer_spot = std::pair{car, spot};
            }
            continue;
        }
        if (section == "[scenario]") {
            std::istringstream fields(value);
            if (key == "plan") {
                std::size_t i{};
                int started = 0, waiting = 0;
                if (fields >> i >> started >> waiting && i < traffic_plans_.size()) {
                    traffic_plans_[i].started = started != 0;
                    traffic_plans_[i].waiting = waiting != 0;
                }
            } else if (key == "held") {
                std::uint32_t service{};
                if (fields >> service) held.insert(service);
            } else if (key == "block") {
                std::size_t i{};
                int released = 0, enabled = 1;
                if (fields >> i >> released >> enabled && i < activity_block_list_.size()) {
                    auto& block = activity_block_list_[i];
                    block.released = released != 0;
                    dispatcher_->enable_block(block_key(block.service, block.point->id), enabled != 0);
                }
            }
            continue;
        }
        if (section != "[train]" || trains.empty()) continue;
        auto& train = trains.back();
        auto& extra = extras.back();
        if (key == "name") {
            train.name = value;
        } else if (key == "role") {
            train.role = value == "driven" ? Role::driven : value == "ai" ? Role::ai : Role::standing;
        } else if (key == "traffic") {
            std::istringstream fields(value);
            fields >> train.tuning.max_speed >> train.tuning.acceleration >> train.tuning.deceleration;
            int stops = 0;
            if (fields >> stops) {
                train.tuning.stop_at_platforms = stops != 0;
                fields >> train.tuning.platform_wait;
                int couples = 0;
                if (fields >> couples) train.tuning.couple = couples != 0;
            }
        } else if (key == "front") {
            std::istringstream fields(value);
            simulation::TrackLocation where;
            int forward = 1;
            if (fields >> where.node >> where.offset >> forward) {
                where.forward = forward != 0;
                train.front = where;
            }
        } else if (key == "car") {
            std::vector<std::string> fields;
            std::size_t start = 0;
            for (;;) {
                const auto tab = value.find('\t', start);
                fields.push_back(value.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
                if (tab == std::string::npos) break;
                start = tab + 1;
            }
            if (fields.size() < 5) continue;
            formats::ConsistEntry entry;
            entry.folder = fields[0];
            entry.name = fields[1];
            entry.engine = fields[2] == "1";
            entry.flipped = fields[3] == "1";
            entry.uid = static_cast<std::uint32_t>(std::strtoul(fields[4].c_str(), nullptr, 10));
            if (fields.size() > 5 && !fields[5].empty()) {
                const auto comma = fields[5].find(',');
                entry.shoes[0] = formats::brake_shoe_from(fields[5].substr(0, comma));
                entry.shoes[1] = comma == std::string::npos ? entry.shoes[0] : formats::brake_shoe_from(fields[5].substr(comma + 1));
            }
            const auto car_key = fields.size() > 6 ? static_cast<std::uint32_t>(std::strtoul(fields[6].c_str(), nullptr, 10)) : 0u;
            train.cars.push_back(std::move(entry));
            train.keys.push_back(car_key);
            if (train.keys.size() == 1) extra.first_key = car_key;
        } else if (key == "cargo") {
            std::istringstream fields(value);
            std::size_t car{};
            simulation::CarLoad load;
            if (fields >> car >> load.cargo >> load.area >> load.volume >> load.mass >> load.count >> load.position[0] >> load.position[1]
                >> load.position[2] >> load.extent[0] >> load.extent[1] >> load.extent[2]) {
                std::getline(fields >> std::ws, load.object);
                extra.cargo.emplace_back(car, std::move(load));
            }
        } else if (key == "service") {
            std::istringstream fields(value);
            std::uint32_t service{}, number{};
            if (fields >> service >> number) train.activity_id = std::pair{service, number};
        } else if (key == "traffic") {
            std::istringstream fields(value);
            int scenario = 0, remove = 1, force = 0;
            std::string remove_time;
            fields >> scenario >> remove >> force >> remove_time >> extra.wait_here >> extra.wait_left;
            extra.scenario_traffic = scenario != 0;
            extra.remove_at_end = remove != 0;
            extra.force_removal = force != 0;
            if (!remove_time.empty() && remove_time != "-") extra.remove_time = std::atoi(remove_time.c_str());
        } else if (key == "route") {
            std::istringstream fields(value);
            if (fields >> extra.leg >> extra.mark) extra.has_route = true;
        } else if (key == "path") {
            extra.path = value;
        } else if (key == "state") {
            extra.state += value + '\n';
        }
    }
    std::erase_if(trains, [](const PlacedTrain& t) { return t.cars.empty(); });
    std::erase_if(extras, [](const SavedTrain& e) { return e.first_key == 0 && e.state.empty() && e.cargo.empty(); });
    if (trains.empty()) {
        if (!none_allowed) return tr("the save has no trains");
        // The map editor's Stop with no trains at Play: those put on since go.
        std::vector<std::uint64_t> ids;
        for (const auto& unit : units_)
            if (unit.train && !unit.remote) ids.push_back(unit.train->id());
        for (const auto id : ids) (void)drop(id);
        return {};
    }
    // The saved keys come back as this world's ids: the same when the world
    // has never given them out (a game loaded at the start), else new ones,
    // the trains' state and the DLLs' following them (the keys are never
    // given twice in a world).
    {
        std::map<std::uint32_t, std::uint32_t> mapped;
        for (auto& train : trains) simulation::restore_saved_keys(car_registry_, train.keys, mapped);
        const auto map_key = [&](const std::uint32_t k) {
            const auto it = mapped.find(k);
            return it != mapped.end() ? it->second : k;
        };
        for (auto& extra : extras) extra.first_key = map_key(extra.first_key);
        for (auto& [k, bytes] : dlls) k = map_key(k);
    }
    pending_game_ = std::move(extras);
    pending_dlls_ = std::move(dlls);
    pending_dll_tries_ = 0;
    pending_engineer_in_cab_ = in_cab;
    pending_engineer_spot_ = in_cab ? engineer_spot : std::nullopt;
    if (activity_) services_held_ = std::move(held);
    request_trains(std::move(trains), tr("saved game"));
    // The САВПЭ's train as saved: its timetable from the user's folder (none
    // saved: none taken, as the game it came from).
    if (savpe_train) {
        take_savpe_train(*savpe_train);
        if (savpe_panel_ && savpe_timetable_) savpe_panel_->set_train(savpe_timetable_->number);
    } else if (savpe_timetable_) {
        savpe_timetable_.reset();
        ++savpe_timetable_version_;
    }
    return {};
}

std::string TrainView::own_state(const std::uint64_t id) {
    auto* unit = find_unit(id);
    if (!unit || unit->remote || !unit->train) return {};
    std::ostringstream out;
    simulation::StateWriter state;
    unit->train->save_state(state);
    std::istringstream lines(state.text());
    for (std::string line; std::getline(lines, line);) out << "state=" << line << '\n';
    if (legacy_ && unit->host) {
        std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> dlls;
        if (legacy_->save_state(dlls)) {
            for (const auto& [key, bytes] : dlls) {
                for (std::size_t i = 0; i < unit->cars.size(); ++i)
                    if (unit->cars[i].key == key) out << "dll=" << i << ' ' << base64_encode(bytes) << '\n';
            }
        }
    } else {
        // Its DLLs do not run here: as they were when it was cut off.
        for (std::size_t i = 0; i < unit->cars.size(); ++i)
            if (const auto it = parted_dlls_.find(unit->cars[i].key); it != parted_dlls_.end())
                out << "dll=" << i << ' ' << base64_encode(it->second) << '\n';
    }
    return out.str();
}

void TrainView::restore_own_state(const std::uint64_t id, const std::string& text) {
    auto* unit = find_unit(id);
    if (!unit || unit->remote || !unit->train) return;
    std::string state;
    std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> dlls;
    std::istringstream input(text);
    for (std::string line; std::getline(input, line);) {
        if (line.rfind("state=", 0) == 0) {
            state += line.substr(6) + '\n';
        } else if (line.rfind("dll=", 0) == 0) {
            const auto space = line.find(' ', 4);
            if (space == std::string::npos) continue;
            const auto index = static_cast<std::size_t>(std::strtoul(line.substr(4, space - 4).c_str(), nullptr, 10));
            if (index < unit->cars.size()) dlls.emplace_back(unit->cars[index].key, base64_decode(std::string_view(line).substr(space + 1)));
        }
    }
    // A state of another consist (kept before a coupling or a cut): neither
    // its cars' nor its DLLs' (by car index, they would go to other cars).
    if (!state.empty()) {
        const simulation::StateReader reader(state);
        std::size_t saved = 0;
        while (reader.has("c" + std::to_string(saved) + ".motion")) ++saved;
        if (saved != 0 && saved != unit->cars.size()) {
            std::cout << trf("net: train state not put back: it is of %zu cars, the train has %zu", saved, unit->cars.size()) << std::endl;
            return;
        }
        // Not where it stands nor how it moves: the server's copy has that
        // as it is now (testers 2026-12-12: a player coming back found his
        // train on the track it stood on minutes before). The cab, the air,
        // the cars' systems.
        unit->train->restore_state(reader, false);
    }
    // The DLLs' state once they run for it (as a saved game's).
    if (!dlls.empty()) {
        pending_dlls_ = std::move(dlls);
        pending_dll_tries_ = 0;
    }
    std::cout << (state.empty() ? trf("net: train state put back (no cars' state, %zu DLL states)", pending_dlls_.size())
                                : trf("net: train state put back (the cars' state, %zu DLL states)", pending_dlls_.size()))
              << std::endl;
}

void TrainView::push_train(const std::uint64_t id, const bool front, const float newtons) {
    auto* unit = find_unit(id);
    if (!unit || unit->remote || !unit->train || !unit->train->placed()) return;
    unit->train->set_push(front, newtons, 0.3);
}

void TrainView::watch_open_ends(const std::uint64_t id) {
    auto* unit = find_unit(id);
    if (!unit || unit->remote || !unit->train || unit->cars.empty()) return;
    const auto& cars = unit->train->cars();
    if (cars.size() != unit->cars.size()) return;
    const auto watch = [&](const std::size_t car, const std::uint8_t end) {
        const auto key = unit->cars[car].key;
        if (std::none_of(parted_.begin(), parted_.end(), [&](const PartedJoint& p) { return p.ahead == key && p.behind == 0 && p.end == end; }))
            parted_.push_back({key, 0, end});
    };
    if (cars.front().coupler_open & simulation::coupler_open_front) watch(0, 1);
    if (cars.back().coupler_open & simulation::coupler_open_rear) watch(cars.size() - 1, 2);
}

// ---------------------------------------------------------------------------
// Placements (docs/placements.md)

std::filesystem::path TrainView::train_states_folder() const {
    return user_data_directory() / "train_states" / std::string(route_.filename());
}

std::filesystem::path TrainView::placement_folder() const {
    return user_data_directory() / "placements" / std::string(route_.filename());
}

std::vector<std::string> TrainView::placements() const {
    std::vector<std::string> names;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(placement_folder(), error)) {
        if (entry.path().extension() != ".placement") continue;
        const auto stem = entry.path().stem().u8string();
        names.emplace_back(stem.begin(), stem.end());
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::optional<std::pair<std::size_t, std::size_t>> TrainView::pick_car(const glm::vec3& eye,
                                                                        const glm::mat4& view_projection,
                                                                        const glm::vec2 aim) const {
    // The car whose length on the screen passes nearest the click (a car
    // 1.5 m above its rails), the nearer of two alike.
    const auto screen = [&](const glm::vec3& p) -> std::optional<glm::vec2> {
        const glm::vec4 clip = view_projection * glm::vec4{p, 1.0f};
        if (clip.w <= 0.1f) return std::nullopt;
        return glm::vec2{clip.x, clip.y} / clip.w;
    };
    std::optional<std::pair<std::size_t, std::size_t>> best;
    float best_score = 0.03f;
    for (std::size_t u = 0; u < units_.size(); ++u) {
        const auto& unit = units_[u];
        if (!unit.train || unit.remote || unit.current.empty()) continue;
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size(); ++i) {
            const auto here = pose(unit, i);
            const glm::vec3 up{0.0f, 1.5f, 0.0f};
            const auto a = screen(here.front + up);
            const auto b = screen(here.rear + up);
            if (!a || !b) continue;
            const glm::vec2 ab = *b - *a;
            const float t = glm::dot(ab, ab) > 1e-12f ? std::clamp(glm::dot(aim - *a, ab) / glm::dot(ab, ab), 0.0f, 1.0f) : 0.0f;
            const float off = glm::distance(aim, *a + ab * t);
            const float score = off + 0.00002f * glm::distance(eye, (here.front + here.rear) * 0.5f);
            if (score < best_score) {
                best_score = score;
                best = std::pair{u, i};
            }
        }
    }
    return best;
}

void TrainView::select_at(const glm::vec3& eye, const glm::mat4& view_projection, const glm::vec2 aim, const bool ctrl, const bool shift) {
    const auto best = pick_car(eye, view_projection, aim);
    if (!best) {
        if (!ctrl && !shift) selection_.clear();
        return;
    }
    const auto& unit = units_[best->first];
    const auto id = unit.train->id();
    std::set<std::uint32_t> all;
    for (const auto& car : unit.cars) all.insert(car.key);
    if (shift) {
        // One car of a train picked already (coupled in it).
        const auto it = selection_.find(id);
        if (it == selection_.end()) return;
        const auto key = unit.cars[best->second].key;
        if (!it->second.erase(key)) it->second.insert(key);
        if (it->second.empty()) selection_.erase(it);
    } else if (ctrl) {
        if (!selection_.erase(id)) selection_[id] = std::move(all);
    } else {
        selection_.clear();
        selection_[id] = std::move(all);
    }
}

namespace {

// A car's box: its ends on the rails, 3.2 m wide, 0.5 .. 4.3 m up.
void add_car_box(const glm::vec3& front, const glm::vec3& rear, const std::uint32_t colour, std::vector<renderer::WideLine>& lines) {
    glm::vec3 along = front - rear;
    glm::vec3 side = glm::cross(along, glm::vec3{0.0f, 1.0f, 0.0f});
    if (glm::length(side) < 1e-4f) return;
    side = glm::normalize(side) * 1.6f;
    const glm::vec3 low{0.0f, 0.5f, 0.0f}, high{0.0f, 4.3f, 0.0f};
    const glm::vec3 c[8] = {front + side + low, front - side + low, rear - side + low, rear + side + low,
                            front + side + high, front - side + high, rear - side + high, rear + side + high};
    static constexpr int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : edges) lines.push_back({c[e[0]], c[e[1]], colour, 2.0f});
}

// The least distance between segments ab and cd.
[[nodiscard]] float segment_distance(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d) {
    const glm::vec3 u = b - a, v = d - c, w = a - c;
    const float uu = glm::dot(u, u), uv = glm::dot(u, v), vv = glm::dot(v, v), uw = glm::dot(u, w), vw = glm::dot(v, w);
    const float den = uu * vv - uv * uv;
    float s = den > 1e-9f ? std::clamp((uv * vw - vv * uw) / den, 0.0f, 1.0f) : 0.0f;
    float t = vv > 1e-9f ? std::clamp((uv * s + vw) / vv, 0.0f, 1.0f) : 0.0f;
    s = uu > 1e-9f ? std::clamp((uv * t - uw) / uu, 0.0f, 1.0f) : 0.0f;
    return glm::distance(a + u * s, c + v * t);
}

} // namespace

void TrainView::add_placement_lines(std::vector<renderer::WideLine>& lines) const {
    for (const auto& unit : units_) {
        if (!unit.train) continue;
        const auto it = selection_.find(unit.train->id());
        if (it == selection_.end()) continue;
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size(); ++i) {
            if (!it->second.contains(unit.cars[i].key)) continue;
            const auto here = pose(unit, i);
            add_car_box(here.front, here.rear, 0xff00e0ffu, lines);
        }
    }
    const std::uint32_t colour = preview_blocked_ ? 0xff3030ffu : 0xff40ff40u;
    for (const auto& unit : preview_units_) {
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size(); ++i) {
            const auto here = pose(unit, i);
            add_car_box(here.front, here.rear, colour, lines);
        }
    }
}

// Each picked train's runs of picked cars as trains of their own, standing:
// a run's front where its first car's front stands, its cars with their
// chocks, handbrakes and shoes, the train's kind, category and state; the
// number left to the server (net/placement.hpp: the file the server and the
// dispatcher's console read, a player's sent to the organiser as it is).
std::string TrainView::save_placement(const std::string& name) const {
    const auto clean = clean_file_name(name);
    if (clean.empty()) return tr("give the placement a name");
    if (selection_.empty()) return tr("pick trains first (a click in the free flight)");
    net::Placement placement;
    placement.route = std::string(route_.filename());
    std::size_t cars = 0;
    for (const auto& unit : units_) {
        if (!unit.train) continue;
        const auto picked = selection_.find(unit.train->id());
        if (picked == selection_.end()) continue;
        const auto front = unit.train->front_end();
        const auto& states = unit.train->cars();
        if (!front || states.size() != unit.cars.size()) continue;
        const auto length_of = [&](const std::size_t i) { return unit.cars[i].definition ? unit.cars[i].definition->length : 0.0f; };
        const double head = states[0].offset + length_of(0) * 0.5;
        // "ЧС2 #3": the number Track control gave it is not the train's.
        auto label = unit.name;
        if (const auto hash = label.rfind(" #"); hash != std::string::npos && label.find_first_not_of("0123456789", hash + 2) == std::string::npos) {
            label.resize(hash);
        }
        const auto category = unit.speed_category();
        for (std::size_t i = 0; i < unit.cars.size();) {
            if (!picked->second.contains(unit.cars[i].key)) {
                ++i;
                continue;
            }
            // From the train's front back to this run's first car's front.
            auto t = *front;
            const double back = head - (states[i].offset + length_of(i) * 0.5);
            if (back > 1e-3) {
                t.reverse();
                t.move(back);
                t.reverse();
            }
            net::PlacementTrain train{.name = net::from_utf8(label),
                                      .kind = static_cast<std::uint16_t>(unit.role == Role::driven ? 1 : unit.role == Role::ai ? 2 : 0),
                                      .subtype = static_cast<std::uint16_t>(category == simulation::TrainCategory::passenger ? 1
                                                                            : category == simulation::TrainCategory::freight ? 2
                                                                                                                              : 0),
                                      .state = static_cast<std::uint8_t>(unit.start_state && *unit.start_state == 0   ? 0
                                                                         : unit.start_state && *unit.start_state == 1 ? 1
                                                                                                                      : 2),
                                      .node = t.node(),
                                      .offset = t.offset(),
                                      .forward = t.forward()};
            for (; i < unit.cars.size() && picked->second.contains(unit.cars[i].key); ++i) {
                const auto& car = unit.cars[i];
                net::PlacementCar out;
                out.flags = (car.flipped ? 1u : 0u) | (car.engine && train.state == 0 ? 2u : 0u)
                          | (static_cast<std::uint32_t>(states[i].chocks & 3u) << 8);
                if (states[i].handbrake > 0.0f) out.handbrake = states[i].handbrake;
                out.file = net::from_utf8(car.folder + "\\" + car.file + (car.engine ? ".eng" : ".wag"));
                out.shoes = std::string(formats::brake_shoe_name(states[i].shoes[0])) + "," + formats::brake_shoe_name(states[i].shoes[1]);
                train.cars.push_back(std::move(out));
                ++cars;
            }
            placement.trains.push_back(std::move(train));
        }
    }
    if (placement.trains.empty()) return tr("pick trains first (a click in the free flight)");
    std::error_code fs_error;
    std::filesystem::create_directories(placement_folder(), fs_error);
    const auto file = placement_folder() / std::filesystem::path(std::u8string(clean.begin(), clean.end())).replace_extension(".placement");
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output << net::write_placement(placement);
    if (!output) return "cannot write " + core::path_text(file);
    return trf("placement %s saved: %zu trains, %zu cars", clean.c_str(), placement.trains.size(), cars);
}

std::optional<std::string> TrainView::placement_text(const std::string& name) const {
    if (!net::placement_name_ok(name)) return std::nullopt;
    std::ifstream input(placement_folder() / std::filesystem::path(std::u8string(name.begin(), name.end()) + u8".placement"), std::ios::binary);
    if (!input) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

std::string TrainView::preview_placement(const std::filesystem::path& file) {
    clear_preview_units();
    preview_stock_.clear();
    preview_trains_.clear();
    preview_blocked_ = false;
    std::ifstream input(file, std::ios::binary);
    if (!input) return "cannot read " + core::path_text(file);
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    std::string error;
    const auto placement = net::parse_placement(text, error);
    if (!error.empty()) return core::path_text(file.filename()) + ": " + error;
    if (!net::placement_route_fits(placement.route, route_.filename())) return trf("a placement of another route (%s)", placement.route.c_str());
    const auto stem = file.stem().u8string();
    std::vector<std::string> problems;
    const auto trains = net::resolve_placement(placement, std::string(stem.begin(), stem.end()),
                                               [this](const std::string& name) { return placement_text(name); }, problems);
    for (const auto& problem : problems) std::cout << trf("placement: %s", problem.c_str()) << std::endl;
    std::size_t missing = 0;
    for (const auto& read : trains) {
        if (read.cars.empty()) continue;
        std::vector<formats::ConsistEntry> entries;
        for (std::size_t i = 0; i < read.cars.size(); ++i) {
            const auto& car = read.cars[i];
            const auto path = net::to_utf8(car.file);
            const auto slash = path.find_last_of("\\/");
            const auto dot = path.find_last_of('.');
            if (slash == std::string::npos || dot == std::string::npos || dot < slash) continue;
            formats::ConsistEntry entry;
            entry.folder = path.substr(0, slash);
            entry.name = path.substr(slash + 1, dot - slash - 1);
            entry.engine = core::fold_case(path.substr(dot)) == ".eng";
            entry.uid = static_cast<std::uint32_t>(i);
            entry.flipped = (car.flags & 1u) != 0;
            entry.cold = (car.flags & 2u) != 0;
            entry.place_drag = car.chocks();
            if (car.handbrake) entry.handbrake = *car.handbrake * 100.0f;
            if (!car.shoes.empty()) {
                const auto comma = car.shoes.find(',');
                entry.shoes[0] = formats::brake_shoe_from(car.shoes.substr(0, comma));
                entry.shoes[1] = comma == std::string::npos ? entry.shoes[0] : formats::brake_shoe_from(car.shoes.substr(comma + 1));
            }
            entries.push_back(std::move(entry));
        }
        auto label = net::to_utf8(read.name);
        if (label.empty()) label = read.number ? "№" + std::to_string(read.number) : std::string(tr("train"));
        Unit unit;
        // A preview: not a train of the world, the mods are not asked about it.
        if (const auto made = make_unit_from(label, entries, unit, preview_stock_, {}, {}, {.ask = false}); !made.empty()) {
            std::cout << trf("placement: %s: %s", label.c_str(), made.c_str()) << std::endl;
            ++missing;
            continue;
        }
        if (!unit.train->place(*network_, read.node, read.offset, read.forward, &error)) {
            std::cout << trf("placement: %s: %s", label.c_str(), error.c_str()) << std::endl;
            ++missing;
            continue;
        }
        // The category for the speed posts (0: by its cars) and the state
        // it starts in, as Track control's "Put a consist here" gives them.
        if (read.subtype == 1) unit.category = simulation::TrainCategory::passenger;
        if (read.subtype == 2) unit.category = simulation::TrainCategory::freight;
        if (read.state <= 1) unit.start_state = read.state;
        if (read.state == 0) {
            for (std::size_t i = 0; i < unit.train->cars().size(); ++i) unit.train->set_air(i, {});
        }
        unit.settle();
        preview_units_.push_back(std::move(unit));
        preview_trains_.push_back(read.from);
    }
    if (preview_units_.empty()) return tr("none of the placement's trains could be put down (see openrts.log)");
    // The track taken: a car of the placement within 2.5 m of a car there.
    for (const auto& unit : preview_units_) {
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size() && !preview_blocked_; ++i) {
            const auto p = pose(unit, i);
            for (const auto& other : units_) {
                for (std::size_t k = 0; k < other.cars.size() && k < other.current.size(); ++k) {
                    const auto q = pose(other, k);
                    if (segment_distance(p.front, p.rear, q.front, q.rear) < 2.5f) {
                        preview_blocked_ = true;
                        break;
                    }
                }
                if (preview_blocked_) break;
            }
        }
    }
    preview_name_.assign(stem.begin(), stem.end());
    std::string shown = trf("%zu trains shown where they will stand", preview_units_.size());
    const auto included = static_cast<std::size_t>(std::count_if(preview_trains_.begin(), preview_trains_.end(), [](const std::string& from) { return !from.empty(); }));
    if (included > 0) shown += "; " + trf("%zu of them from the placements it includes", included);
    if (missing > 0) shown += "; " + trf("%zu could not be made", missing);
    if (!problems.empty()) shown += "; " + trf("%zu included placements missing (see openrts.log)", problems.size());
    if (preview_blocked_) shown += "; " + std::string(tr("the track there is taken"));
    return shown;
}

std::string TrainView::place_preview() {
    if (preview_units_.empty()) return tr("show a placement first");
    if (preview_blocked_) return tr("the track there is taken: move the trains standing there first");
    const bool first = units_.empty();
    const auto count = preview_units_.size();
    for (auto& definition : preview_stock_) stock_.push_back(std::move(definition));
    preview_stock_.clear();
    for (auto& unit : preview_units_) {
        number_cars(unit);
        unit.name += " #" + std::to_string(++spawned_);
        unit.role = Role::standing;
        unit.settle();
        unit.train->set_asleep(true);
        units_.push_back(std::move(unit));
        attach_role(units_.back());
    }
    clear_preview_units();
    preview_trains_.clear();
    if (first) {
        if (const auto error = set_role(units_.front().train->id(), Role::driven); !error.empty()) return error;
    }
    return trf("placement %s put down: %zu trains", preview_name_.c_str(), count);
}

std::string TrainView::train_layout(const std::uint64_t id, ConsistLayout& layout) const {
    const auto* unit = find_unit(id);
    if (!unit || !unit->train) return "no such train";
    const auto& cars = unit->train->cars();
    if (cars.empty()) return "the train has no cars";
    layout = {.name = unit->name, .length = unit->train->length()};
    const double head = cars.front().offset + cars.front().definition->length * 0.5;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const float length = cars[i].definition->length;
        layout.lengths.push_back(length);
        layout.fronts.push_back(head - (cars[i].offset + length * 0.5));
        layout.engines.push_back(cars[i].definition->engine.has_value());
    }
    return {};
}

std::string TrainView::move_train(const std::uint64_t id, const simulation::TrackLocation& head) {
    auto* unit = find_unit(id);
    if (!unit || !unit->train) return "no such train";
    if (unit->remote) return "the server moves it";
    if (std::abs(unit->train->speed()) > 0.1) return "stop the train first";
    const auto before = unit->train->front_end();
    if (!before) return "the train is not on the track";
    const simulation::TrackLocation old{before->node(), before->offset(), before->forward()};
    dispatcher_->clear(id);
    unit->train->vacate();
    std::string error;
    if (!unit->train->place(*network_, head.node, head.offset, head.forward, &error)) {
        std::string ignored;
        (void)unit->train->place(*network_, old.node, old.offset, old.forward, &ignored);
        unit->settle();
        return error.empty() ? std::string("the train does not fit there") : error;
    }
    unit->still = 0.0f;
    unit->settle();
    return {};
}

std::uint8_t TrainView::train_chocks(const std::uint64_t id) const {
    const auto* unit = find_unit(id);
    if (!unit || !unit->train || unit->train->cars().empty()) return 0;
    const auto& cars = unit->train->cars();
    return static_cast<std::uint8_t>(((cars.front().chocks & simulation::chock_front) ? 1u : 0u)
                                     | ((cars.back().chocks & simulation::chock_rear) ? 2u : 0u));
}

std::string TrainView::set_train_chocks(const std::uint64_t id, const std::uint8_t chocks) {
    auto* unit = find_unit(id);
    if (!unit || !unit->train || unit->train->cars().empty()) return "no such train";
    if (unit->remote) return "the server puts them";
    auto& train = *unit->train;
    const auto last = train.cars().size() - 1;
    for (std::size_t i = 0; i <= last; ++i) train.set_car_flags(i, simulation::Train::CarFlags::chocks, simulation::chock_front | simulation::chock_rear, false);
    if (chocks & 1u) train.set_car_flags(0, simulation::Train::CarFlags::chocks, simulation::chock_front, true);
    if (chocks & 2u) train.set_car_flags(last, simulation::Train::CarFlags::chocks, simulation::chock_rear, true);
    return {};
}

void TrainView::draw_placements() {
    if (!ImGui::TreeNode(tr("Placements##train_placements"))) return;
    ImGui::Checkbox(tr("Pick trains with the mouse (free flight)"), &selecting_);
    ImGui::TextDisabled("%s", tr("(a click: a train; Ctrl+click: one more or one less; Shift+click: a car of a picked train, out or back)"));
    std::size_t cars = 0;
    for (const auto& [_, keys] : selection_) cars += keys.size();
    ImGui::Text(tr("Picked: %zu trains, %zu cars"), selection_.size(), cars);
    if (!selection_.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Clear##placement"))) selection_.clear();
    }
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##placement_name", tr("name"), placement_name_.data(), placement_name_.size());
    ImGui::SameLine();
    ImGui::BeginDisabled(selection_.empty());
    if (ImGui::Button(tr("Save the picked trains"))) message_ = save_placement(placement_name_.data());
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", trf("the files: %s (the dispatcher's console and the server read them as they are)", core::path_text(placement_folder()).c_str()).c_str());
    const auto saved = placements();
    if (saved.empty()) {
        ImGui::TextDisabled("%s", tr("No placements on this route yet."));
    } else {
        placement_choice_ = std::clamp(placement_choice_, 0, static_cast<int>(saved.size()) - 1);
        if (ImGui::BeginListBox("##placements", ImVec2(-1.0f, 110.0f))) {
            for (int i = 0; i < static_cast<int>(saved.size()); ++i)
                if (ImGui::Selectable(saved[static_cast<std::size_t>(i)].c_str(), i == placement_choice_)) placement_choice_ = i;
            ImGui::EndListBox();
        }
        const auto& chosen = saved[static_cast<std::size_t>(placement_choice_)];
        const auto file = placement_folder() / std::filesystem::path(std::u8string(chosen.begin(), chosen.end()) + u8".placement");
        if (ImGui::Button(tr("Show where they stand"))) message_ = preview_placement(file);
        ImGui::SameLine();
        ImGui::BeginDisabled(preview_units_.empty() || preview_blocked_);
        if (ImGui::Button(tr("Put them down"))) message_ = place_preview();
        ImGui::EndDisabled();
        if (!preview_units_.empty()) {
            ImGui::SameLine();
            if (ImGui::Button(tr("Cancel##placement"))) {
                clear_preview_units();
                preview_stock_.clear();
                preview_trains_.clear();
                message_.clear();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("Delete##placement"))) {
            std::error_code fs_error;
            std::filesystem::remove(file, fs_error);
            message_ = trf("placement %s deleted", chosen.c_str());
        }
        // The placements it includes: put with it (theirs in turn).
        if (const auto text = placement_text(chosen)) {
            std::string error;
            auto placement = net::parse_placement(*text, error);
            if (error.empty()) {
                bool changed = false;
                ImGui::TextUnformatted(trf("Includes (%zu):", placement.includes.size()).c_str());
                for (std::size_t i = 0; i < placement.includes.size(); ++i) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(trf("%s ×##inc%zu", placement.includes[i].c_str(), i).c_str())) {
                        placement.includes.erase(placement.includes.begin() + static_cast<std::ptrdiff_t>(i));
                        changed = true;
                        break;
                    }
                }
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::BeginCombo("##include_other", tr("include another placement"))) {
                    for (const auto& other : saved) {
                        if (other == chosen || std::find(placement.includes.begin(), placement.includes.end(), other) != placement.includes.end()) continue;
                        if (ImGui::Selectable(other.c_str())) {
                            placement.includes.push_back(other);
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                if (changed) {
                    std::ofstream output(file, std::ios::binary | std::ios::trunc);
                    output << net::write_placement(placement);
                    message_ = output ? trf("placement %s: %zu included", chosen.c_str(), placement.includes.size()) : "cannot write " + core::path_text(file);
                }
            }
        }
    }
    ImGui::TreePop();
}

// The saved trains stand: each one's state, scenario fields and path back;
// then the engineer. The DLLs' states wait for the host (update).
void TrainView::apply_saved_game() {
    for (auto& unit : units_) {
        if (unit.cars.empty() || !unit.train) continue;
        const auto key = unit.cars.front().key;
        const auto it = std::find_if(pending_game_.begin(), pending_game_.end(), [&](const SavedTrain& s) { return s.first_key == key; });
        if (it == pending_game_.end()) continue;
        const auto& saved = *it;
        unit.scenario_traffic = saved.scenario_traffic;
        unit.remove_at_end = saved.remove_at_end;
        unit.force_removal = saved.force_removal;
        unit.remove_time = saved.remove_time;
        unit.wait_here = saved.wait_here;
        unit.wait_left = saved.wait_left;
        const auto id = unit.train->id();
        if (saved.has_route) {
            std::string error;
            if (unit.activity_id && activity_) {
                const auto service = std::find_if(activity_->services.begin(), activity_->services.end(),
                                                  [&](const formats::ActivityService& s) { return s.id == unit.activity_id->first; });
                if (service != activity_->services.end()) error = give_activity_path(unit, *service);
            } else if (!saved.path.empty()) {
                const auto path = std::find_if(paths_.begin(), paths_.end(), [&](const formats::TrainPath& p) { return p.file == saved.path; });
                if (path != paths_.end()) error = assign_route_path(id, *path);
            }
            if (!error.empty()) std::cout << trf("saved game: %s: %s", unit.name.c_str(), error.c_str()) << std::endl;
            dispatcher_->restore_progress(id, saved.leg, saved.mark);
        }
        if (!saved.state.empty()) unit.train->restore_state(simulation::StateReader(saved.state));
        // Its cargo back, and the cars' masses with it.
        std::map<std::size_t, std::vector<simulation::CarLoad>> loads;
        for (const auto& [car, load] : saved.cargo) loads[car].push_back(load);
        for (auto& [car, list] : loads) {
            if (car >= unit.cars.size() || !unit.cars[car].cargo) continue;
            unit.cars[car].cargo->restore(std::move(list));
            const auto u = static_cast<std::size_t>(&unit - units_.data());
            cargo_changed(u, car);
        }
        unit.settle();
    }
    pending_game_.clear();
    // In the cab he was in, where he was in it.
    if (pending_engineer_in_cab_ && pending_engineer_spot_ && !units_.empty() && pending_engineer_spot_->first != cab_car_)
        change_cab(pending_engineer_spot_->first);
    if (pending_engineer_in_cab_ && cab_) {
        set_engineer(true);
        if (pending_engineer_spot_ && pending_engineer_spot_->first == cab_car_) {
            auto spot = pending_engineer_spot_->second;
            // OPENRTS_CAB_LOOK_ADD=<yaw>,<pitch> (radians; automated checks):
            // the head turned that much more than saved.
            if (const char* add = std::getenv("OPENRTS_CAB_LOOK_ADD")) {
                float yaw = 0.0f, pitch = 0.0f;
                if (std::sscanf(add, "%f,%f", &yaw, &pitch) >= 1) {
                    spot.look_yaw += yaw;
                    spot.look_pitch += pitch;
                }
            }
            engineer_.put(*cab_, spot);
        }
    }
    pending_engineer_in_cab_ = false;
    pending_engineer_spot_.reset();
}

std::string TrainView::load_situation(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return "cannot read " + core::path_text(file);
    std::vector<PlacedTrain> saved;
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "[train]") {
            saved.emplace_back();
            continue;
        }
        const auto equals = line.find('=');
        if (equals == std::string::npos || saved.empty() || line.starts_with('#')) continue;
        const auto key = line.substr(0, equals);
        const auto value = line.substr(equals + 1);
        auto& train = saved.back();
        if (key == "name") {
            train.name = value;
        } else if (key == "role") {
            train.role = value == "driven" ? Role::driven : value == "ai" ? Role::ai : Role::standing;
        } else if (key == "traffic") {
            std::istringstream fields(value);
            fields >> train.tuning.max_speed >> train.tuning.acceleration >> train.tuning.deceleration;
            int stops = 0;
            if (fields >> stops) {
                train.tuning.stop_at_platforms = stops != 0;
                fields >> train.tuning.platform_wait;
                int couples = 0;
                if (fields >> couples) train.tuning.couple = couples != 0;
            }
        } else if (key == "front") {
            std::istringstream fields(value);
            simulation::TrackLocation where;
            int forward = 1;
            if (fields >> where.node >> where.offset >> forward) {
                where.forward = forward != 0;
                train.front = where;
            }
        } else if (key == "car") {
            std::vector<std::string> fields;
            std::size_t start = 0;
            for (;;) {
                const auto tab = value.find('\t', start);
                fields.push_back(value.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
                if (tab == std::string::npos) break;
                start = tab + 1;
            }
            if (fields.size() < 5) continue;
            formats::ConsistEntry entry;
            entry.folder = fields[0];
            entry.name = fields[1];
            entry.engine = fields[2] == "1";
            entry.flipped = fields[3] == "1";
            entry.uid = static_cast<std::uint32_t>(std::strtoul(fields[4].c_str(), nullptr, 10));
            if (fields.size() > 5) {
                const auto comma = fields[5].find(',');
                entry.shoes[0] = formats::brake_shoe_from(fields[5].substr(0, comma));
                entry.shoes[1] = comma == std::string::npos ? entry.shoes[0] : formats::brake_shoe_from(fields[5].substr(comma + 1));
            }
            train.cars.push_back(std::move(entry));
        }
    }
    std::erase_if(saved, [](const PlacedTrain& train) { return !train.front || train.cars.empty(); });
    if (saved.empty()) return trf("no trains in %s", core::path_text(file.filename()).c_str());
    return put_back(std::move(saved), tr("situation"));
}

std::uint64_t TrainView::add_remote(const PlacedTrain& placed, std::string* error) {
    return add_unit(placed, true, error);
}

std::uint64_t TrainView::add_local(const PlacedTrain& placed, std::string* error) {
    const auto id = add_unit(placed, false, error);
    // With the player's DLLs running it joins their host, as a part cut off
    // does: its DLLs are bound when the player gets in, and go on when he
    // leaves (RTS binds a DLL to its car once, 0x5026FC).
    if (auto* unit = id != 0 && legacy_ ? find_unit(id) : nullptr) {
        unit->host = true;
        if (!reconsist_host()) {
            std::fprintf(stderr, "%s\n", trf("locomotive DLLs: train %s not taken in", unit->name.c_str()).c_str());
            if (auto* again = find_unit(id)) again->host = false;
            reconsist_host();
        }
    }
    return id;
}

std::uint64_t TrainView::add_unit(const PlacedTrain& placed, const bool remote, std::string* error) {
    if (!placed.front || placed.cars.empty()) {
        if (error) *error = "no place or no cars";
        return 0;
    }
    Unit unit;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    if (auto problem = make_unit_from(placed.name, placed.cars, unit, stock, placed.keys, placed.stand_ins); !problem.empty()) {
        if (error) *error = std::move(problem);
        return 0;
    }
    const auto& where = *placed.front;
    std::string problem;
    if (!unit.train->place(*network_, where.node, where.offset, where.forward, &problem)) {
        if (error) *error = std::move(problem);
        return 0;
    }
    for (auto& definition : stock) stock_.push_back(std::move(definition));
    unit.role = Role::standing;
    unit.remote = remote;
    unit.train->set_asleep(true);
    number_cars(unit);
    unit.settle();
    const auto id = unit.train->id();
    units_.push_back(std::move(unit));
    return id;
}

void TrainView::set_remote_light(const std::uint64_t id, const std::size_t car, const std::size_t light, const bool on) {
    for (auto& unit : units_) {
        if (unit.train->id() != id || !unit.remote || car >= unit.cars.size()) continue;
        lights_of(unit.cars[car]).set_sent(light, on);
    }
}

void TrainView::set_remote_view(const std::uint64_t id, const std::size_t car, const std::vector<std::uint8_t>& lights,
                                const std::vector<std::uint16_t>& streams, const bool whole) {
    for (auto& unit : units_) {
        if (unit.train->id() != id || !unit.remote || car >= unit.cars.size()) continue;
        auto& c = unit.cars[car];
        auto& lit = lights_of(c);
        for (std::size_t k = 0; k < lights.size(); ++k) lit.set_sent(k, lights[k] != 0);
        if (!whole) continue;
        if (c.sound && !streams.empty() && c.view_streams.size() == streams.size()) {
            const auto here = c.sound->stream_states();
            if (here.size() == streams.size()) {
                std::vector<std::uint32_t> want(streams.size(), audio::SoundInstance::leave);
                bool any = false;
                for (std::size_t s = 0; s < streams.size(); ++s) {
                    if (c.view_streams[s] != streams[s] || here[s].current == streams[s]) continue;
                    want[s] = streams[s];
                    any = true;
                }
                if (any) {
                    std::cout << trf("net: train %llu car %zu: its sound set as its owner's", static_cast<unsigned long long>(id), car + 1)
                              << std::endl;
                    c.sound->sync(want);
                }
            }
        }
        c.view_streams = streams;
    }
}

void TrainView::set_remote_pipe_ends(const std::uint64_t id, const std::size_t car, const std::uint8_t ends) {
    auto* unit = find_unit(id);
    if (!unit || !unit->remote || car >= unit->train->cars().size()) return;
    const auto now = unit->train->cars()[car].pipe_ends;
    if (now == ends) return;
    using Flags = simulation::Train::CarFlags;
    unit->train->set_car_flags(car, Flags::pipe_ends, static_cast<std::uint8_t>(now & ~ends), false);
    unit->train->set_car_flags(car, Flags::pipe_ends, static_cast<std::uint8_t>(ends & ~now), true);
}

std::optional<TrainView::ShownCars> TrainView::shown_cars(const std::uint64_t id) const {
    const auto* unit = find_unit(id);
    if (!unit || unit->remote || !unit->train) return std::nullopt;
    const auto& train = *unit->train;
    ShownCars out;
    if (unit == &units_.front()) {
        out.driven = driven_car();
        if (const auto ur = out.driven < train.cars().size() ? equalising_of(0, out.driven) : std::nullopt) out.equalising = *ur;
    }
    const auto joints = train.joint_forces();
    out.cars.reserve(train.cars().size());
    for (std::size_t i = 0; i < train.cars().size(); ++i) {
        const auto& s = train.cars()[i];
        out.cars.push_back({.pipe_ends = s.pipe_ends,
                            .chocks = s.chocks,
                            .valves = s.valves,
                            .handbrake = static_cast<std::uint8_t>(std::lround(std::clamp(s.handbrake, 0.0f, 1.0f) * 100.0f)),
                            .pipe = s.pipe,
                            .auxiliary = s.auxiliary,
                            .control = s.control,
                            .cylinder = s.cylinder,
                            .independent = s.independent,
                            .main_reservoir = s.main_reservoir,
                            .force = s.force,
                            .brake_force = s.brake_force,
                            .joint = i < joints.size() ? joints[i] : 0.0f});
    }
    return out;
}

void TrainView::set_shown_cars(const std::uint64_t id, ShownCars cars) {
    auto* unit = find_unit(id);
    if (!unit || !unit->remote || !unit->train) return;
    auto& train = *unit->train;
    using Flags = simulation::Train::CarFlags;
    // Only what differs is set: a flag set wakes nothing here (the train is
    // not stepped), but keeps its hoses' and chocks' sounds to changes.
    const auto set_bits = [&](const std::size_t i, const Flags which, const std::uint8_t now, const std::uint8_t want) {
        if (now == want) return;
        train.set_car_flags(i, which, static_cast<std::uint8_t>(now & ~want), false);
        train.set_car_flags(i, which, static_cast<std::uint8_t>(want & ~now), true);
    };
    for (std::size_t i = 0; i < cars.cars.size() && i < train.cars().size(); ++i) {
        const auto& c = cars.cars[i];
        const auto& s = train.cars()[i];
        train.set_air(i, {.pipe = c.pipe, .charging_pipe = s.charging_pipe, .cylinder = c.cylinder, .auxiliary = c.auxiliary,
                          .control = c.control, .main_reservoir = c.main_reservoir});
        train.set_shown(i, c.force, c.brake_force, c.independent);
        train.set_handbrake(i, static_cast<float>(c.handbrake) / 100.0f);
        set_bits(i, Flags::pipe_ends, s.pipe_ends, c.pipe_ends);
        set_bits(i, Flags::chocks, s.chocks, c.chocks);
        set_bits(i, Flags::valves, s.valves, c.valves);
    }
    unit->shown = std::move(cars);
}

void TrainView::set_remote_derail(const std::uint64_t id, const std::vector<std::uint8_t>& derailed,
                                  const std::vector<std::array<float, 3>>& rolls) {
    auto* unit = find_unit(id);
    if (!unit || !unit->remote) return;
    auto& train = *unit->train;
    for (std::size_t i = 0; i < train.cars().size(); ++i) {
        const bool off = i < derailed.size() && derailed[i] != 0;
        float now = 0.0f, rest = 0.0f;
        for (const auto& r : rolls) {
            if (static_cast<std::size_t>(r[0]) != i) continue;
            now = r[1];
            rest = r[2];
        }
        train.show_car_derailed(i, off, now, rest);
    }
}

std::vector<TrainView::CabDoors> TrainView::cab_doors() const {
    std::vector<CabDoors> out;
    const auto add = [&](const CabView* cab, const std::size_t car) {
        if (!cab || car == SIZE_MAX) return;
        for (const auto& c : out)
            if (c.car == car) return;
        CabDoors d{.car = car, .cab = cab};
        for (std::size_t j = 0; j < cab->description().doors.size(); ++j) d.open.push_back(cab->door_wanted(j) ? 1 : 0);
        for (std::size_t j = 0; j < cab->description().windows.size(); ++j) d.windows.push_back(cab->window_wanted(j) ? 1 : 0);
        if (!d.open.empty() || !d.windows.empty()) out.push_back(std::move(d));
    };
    // Only the cab he stands in: a helper sees the engineer's cab from
    // another one, and its doors are the engineer's to tell (testers
    // 2026-11-21: doors opening and shutting by themselves with a helper
    // in the other cab).
    if (engineer_car_ == cab_car_) add(cab_.get(), cab_car_);
    else add(visit_cab_.get(), engineer_car_);
    return out;
}

void TrainView::set_cab_doors(const std::size_t car, const std::vector<std::uint8_t>& open, const std::vector<std::uint8_t>* windows,
                              const bool sound) {
    const auto apply = [&](CabView* cab) {
        if (!cab) return;
        for (std::size_t j = 0; j < open.size() && j < cab->description().doors.size(); ++j) cab->want_door(j, open[j] != 0, sound);
        if (windows)
            for (std::size_t j = 0; j < windows->size() && j < cab->description().windows.size(); ++j)
                cab->want_window(j, (*windows)[j] != 0, sound);
    };
    if (car == cab_car_) apply(cab_.get());
    if (car == engineer_car_) apply(visit_cab_.get());
    if (!units_.empty() && car < units_.front().cars.size()) {
        if (const auto kept = board_cabs_.find(units_.front().cars[car].key); kept != board_cabs_.end()) apply(kept->second.get());
    }
}

std::vector<std::uint8_t> TrainView::door_groups(const std::uint64_t id) const {
    std::vector<std::uint8_t> out;
    const auto* unit = find_unit(id);
    if (!unit || unit->remote) return out;
    for (const auto& car : unit->cars) out.push_back(doors_of(car).open_groups());
    return out;
}

void TrainView::set_remote_doors(const std::uint64_t id, const std::vector<std::uint8_t>& groups) {
    auto* unit = find_unit(id);
    if (!unit || !unit->remote) return;
    for (std::size_t i = 0; i < unit->cars.size() && i < groups.size(); ++i) doors_of(unit->cars[i]).groups_open = groups[i];
}

void TrainView::set_remote_look(const std::uint64_t id, const std::size_t car, const std::uint8_t pantographs,
                                const bool running) {
    for (auto& unit : units_) {
        if (unit.train->id() != id || !unit.remote || car >= unit.cars.size()) continue;
        auto& c = unit.cars[car];
        pantographs_of(c).sent = pantographs;
        // A diesel runs or stands cold (RTS: LocoFlags bit 3, 0x4C3DE0).
        if (c.definition && c.definition->engine && c.definition->engine->kind == formats::EngineKind::diesel) c.cold = !running;
    }
}

std::vector<TrainView::CarSound> TrainView::take_sound(const std::uint64_t id) {
    std::vector<CarSound> out;
    auto* unit = find_unit(id);
    if (!unit || unit->remote) return out;
    for (auto& car : unit->cars) {
        CarSound s;
        s.triggers = std::move(car.net_triggers);
        car.net_triggers.clear();
        s.vars = car.net_vars;
        s.travelled = car.net_travelled;
        out.push_back(std::move(s));
    }
    return out;
}

void TrainView::remote_sound_trigger(const std::uint64_t id, const std::size_t car, const std::uint32_t code) {
    for (auto& unit : units_) {
        if (unit.train->id() != id || !unit.remote || car >= unit.cars.size()) continue;
        auto& pending = sounds_of(unit.cars[car]).triggers;
        if (pending.size() < 96) pending.push_back(code);
    }
}

std::vector<TrainView::CarSoundState> TrainView::sound_state_of(const std::uint64_t id) const {
    std::vector<CarSoundState> out;
    const auto* unit = find_unit(id);
    if (!unit || unit->remote) return out;
    for (const auto& car : unit->cars) {
        CarSoundState s;
        s.vars = car.net_vars;
        s.travelled = car.net_travelled;
        // Its streams while its exterior group is on here: off (the
        // engineer in the cab) they are not known, as with the sound off.
        // Until 2026-12-07 another player heard the ЧМЭ2's diesel stop
        // within 5 s of starting while its engineer sat in the cab.
        if (car.sound && car.sound->active()) s.streams = car.sound->stream_states();
        out.push_back(std::move(s));
    }
    return out;
}

void TrainView::restore_remote_sound(const std::uint64_t id, const std::size_t car, const std::vector<std::uint32_t>& current) {
    for (auto& unit : units_) {
        if (unit.train->id() != id || !unit.remote || car >= unit.cars.size()) continue;
        auto& c = unit.cars[car];
        if (c.sound) {
            c.sound->restore(current);
        } else {
            c.remote_sound_restore = current;
        }
    }
}

void TrainView::set_remote_sound(const std::uint64_t id, const std::size_t car, const std::array<float, 8>& vars) {
    for (auto& unit : units_) {
        if (unit.train->id() != id || !unit.remote || car >= unit.cars.size()) continue;
        sounds_of(unit.cars[car]).vars = vars;
    }
}

void TrainView::set_remote_traffic(const std::uint64_t id, const bool traffic, const float throttle, const bool pulling) {
    for (auto& unit : units_) {
        if (unit.train->id() != id || !unit.remote) continue;
        unit.remote_traffic = traffic;
        unit.remote_throttle = throttle;
        unit.remote_pulling = pulling;
    }
}

void TrainView::set_category(const std::uint64_t id, const simulation::TrainCategory category) {
    if (auto* unit = find_unit(id)) unit->category = category;
}

std::string TrainView::place_driven(PlacedTrain train) {
    train.role = Role::driven;
    std::vector<PlacedTrain> trains;
    trains.push_back(std::move(train));
    return put_back(std::move(trains), tr("server"));
}

TrainView::DerailLook TrainView::derail_of(const std::uint64_t id) const {
    DerailLook out;
    const auto* unit = find_unit(id);
    if (!unit || unit->remote || !unit->train->derailed()) return out;
    const auto& states = unit->train->cars();
    out.derailed.assign(states.size(), 0);
    for (std::size_t i = 0; i < states.size(); ++i) {
        if (!states[i].derailed) continue;
        out.derailed[i] = 1;
        const auto body = body_pose(*unit, i, false);
        if (!body) continue;
        CarDerail d;
        d.car = i;
        glm::vec3 along{body->transform[2]};
        along.y = 0.0f;
        if (glm::length(along) > 1e-4f) d.heading = glm::normalize(along);
        d.position = renderer::route_position(glm::vec3{body->transform[3]}, origin_);
        d.tilt = states[i].tilt;
        d.tilt_target = states[i].tilt_target;
        d.weight = (states[i].definition ? states[i].definition->mass : 0.0f) * 9.81f;
        out.cars.push_back(d);
    }
    return out;
}

std::vector<TrainView::CarLook> TrainView::look_of(const std::uint64_t id) const {
    std::vector<CarLook> out;
    const auto* unit = find_unit(id);
    if (!unit || unit->remote) return out;
    for (const auto& car : unit->cars) {
        CarLook look;
        if (car.definition && car.definition->engine) {
            look.kind = car.definition->engine->kind == formats::EngineKind::electric ? 1
                      : car.definition->engine->kind == formats::EngineKind::diesel   ? 2
                                                                                       : 0;
        }
        look.pantographs = pantographs_of(car).wanted;
        look.running = !car.cold;
        if (car.definition) {
            const auto& lights = car.definition->lights;
            const auto& state = lights_of(car);
            for (std::size_t k = 0; k < lights.size(); ++k) {
                LightLook l;
                l.on = k < state.lit.size() && state.lit[k] != 0;
                if (!lights[k].states.empty()) {
                    const auto shown = k < state.runners.size() ? state.runners[k].state : 0;
                    l.state = &lights[k].states[(std::min)(shown, lights[k].states.size() - 1)];
                }
                look.lights.push_back(l);
            }
        }
        out.push_back(std::move(look));
    }
    return out;
}

simulation::Train* TrainView::find_train(const std::uint64_t id) {
    for (auto& unit : units_) {
        if (unit.train->id() == id) return unit.train.get();
    }
    return nullptr;
}

void TrainView::show_remote_now(const std::uint64_t id) {
    for (auto& unit : units_) {
        if (!unit.remote || !unit.train || unit.train->id() != id) continue;
        // The places and the wheels' turn as they are now, both ends of the
        // blend; the bodies on their springs stay drawn between the steps.
        unit.previous = unit.current = unit.train->placements();
        unit.current_travelled.resize(unit.train->cars().size());
        for (std::size_t i = 0; i < unit.current_travelled.size(); ++i) unit.current_travelled[i] = unit.train->cars()[i].travelled;
        unit.previous_travelled = unit.current_travelled;
        unit.take_rolled();
        unit.previous_rolled = unit.current_rolled;
        return;
    }
}

bool TrainView::remove_train(const std::uint64_t id) {
    const auto it = std::find_if(units_.begin(), units_.end(), [id](const Unit& unit) { return unit.train->id() == id; });
    if (it == units_.end() || it == units_.begin() && it->role == Role::driven) return false;
    // The train the player is at the controls of: out of its cab first (its
    // cab, his hands and his view are on its unit).
    if (helping_ && id == helping_) {
        stop_helping();
        return remove_train(id);
    }
    dispatcher_->clear(id);
    it->train->vacate();
    if (follow_id_ == id) follow_id_ = 0;
    retire_sounds(*it);
    const bool host = it->host && legacy_ != nullptr;
    // Its cars' definitions (made for each car alone, make_unit_from); a
    // car of the DLL host's keeps its own, the host parks it by its key.
    std::vector<const formats::WagonDefinition*> gone;
    if (!it->host)
        for (const auto& car : it->cars) gone.push_back(car.definition);
    units_.erase(it);
    // Its cars leave the DLL host, which keeps them by their keys with their
    // DLLs' state, for when they come back (another train's cut, given back).
    if (host && !units_.empty()) reconsist_host();
    release_stock(gone);
    return true;
}

// A network game takes trains off and puts them on again all game long (a
// train added again, coupled, cut, out of play and back), each time with
// its cars' definitions read anew into stock_; the old ones stayed there
// for good, some 11 KB a car: 270 MB of the 415 MB a test of 2026-12-21
// grew by over 2800 trains (23,000 cars) put on again (owner's report of
// 2026-12-19: the memory committed grew to 12.7 GB over an event). Freed
// once no car holds one (a car moved to another train keeps its own), nor
// the inspector's held light. The engine's brakes worked out by its address
// go with it: a new definition there would read another's.
void TrainView::release_stock(const std::vector<const formats::WagonDefinition*>& gone) {
    std::unordered_set<const formats::WagonDefinition*> unheld(gone.begin(), gone.end());
    unheld.erase(nullptr);
    unheld.erase(held_light_type_);
    for (const auto& unit : units_)
        for (const auto& car : unit.cars) unheld.erase(car.definition);
    if (unheld.empty()) return;
    std::erase_if(stock_, [&](const std::unique_ptr<formats::WagonDefinition>& owned) {
        if (!unheld.contains(owned.get())) return false;
        if (owned->engine) brakes_parameters_.erase(&*owned->engine);
        return true;
    });
}

bool TrainView::drop(const std::uint64_t id) {
    if (helping_ && id == helping_) stop_helping();
    auto* unit = find_unit(id);
    if (!unit) return false;
    if (unit != &units_.front() || unit->role != Role::driven) {
        if (unit != &units_.front()) return remove(id).empty();
        // The front without a driver (another client's, or one standing).
        dispatcher_->clear(id);
        unit->train->vacate();
        retire_sounds(*unit);
        units_.erase(units_.begin());
        if (follow_id_ == id) follow_id_ = 0;
        return true;
    }
    // The driven train: the player leaves it where he is; its DLLs, cab and
    // keyboard go with it (RTS: the train out of play, 0x4C3DE0).
    set_engineer(false);
    native_.reset();
    legacy_.reset();
    legacy_status_.clear();
    for (auto& each : units_) {
        each.host = false;
        each.host_train = SIZE_MAX;
    }
    host_keys_.clear();
    driver_.reset();
    cab_.reset();
    visit_cab_.reset();
    cab_requested_ = false;
    visit_requested_ = false;
    cab_car_ = SIZE_MAX;
    engineer_car_ = SIZE_MAX;
    dispatcher_->clear(id);
    unit->train->vacate();
    retire_sounds(*unit);
    units_.erase(units_.begin());
    if (follow_id_ == id) follow_id_ = 0;
    follow_ = false;
    consist_.clear();
    std::cout << tr("the driven train is gone: the player is out where he was") << std::endl;
    return true;
}

bool TrainView::give_away(const std::uint64_t id) {
    auto* unit = find_unit(id);
    if (!unit || unit->remote) return false;
    if (unit == &units_.front() && unit->role == Role::driven) {
        // The player leaves it where he is; its DLLs stay with the host.
        set_engineer(false);
        native_.reset();
        driver_.reset();
        cab_.reset();
        visit_cab_.reset();
        cab_requested_ = false;
        visit_requested_ = false;
        cab_car_ = SIZE_MAX;
        engineer_car_ = SIZE_MAX;
        follow_ = false;
        consist_.clear();
        std::cout << tr("the driven train is another player's now: the player is out where he was") << std::endl;
    }
    unit->role = Role::standing;
    unit->remote = true;
    unit->traffic.reset();
    unit->train->set_kinematic(false);
    for (std::size_t i = 0; i < unit->train->cars().size(); ++i) unit->train->set_module(i, nullptr);
    unit->train->set_asleep(true);
    dispatcher_->clear(id);
    shared_sound_.erase(id);
    boardable_.erase(id);
    if (legacy_ && unit->host) reconsist_host();
    return true;
}

bool TrainView::take_back(const std::uint64_t id) {
    auto* unit = find_unit(id);
    if (!unit || !unit->remote) return false;
    unit->remote = false;
    unit->role = Role::standing;
    for (auto& car : unit->cars) {
        lights_of(car).sent.clear();
        sounds_of(car).vars.reset();
    }
    // Its DLLs, bound while it was ours, go on where they stopped; a train
    // never ours joins the player's host, to be bound when he gets in.
    if (legacy_) {
        unit->host = true;
        reconsist_host();
        if (const auto back = legacy_->take_restored()) {
            std::cout << trf("locomotive DLLs: %zu cars of %s back with their DLLs as they left them", back, unit->name.c_str()) << std::endl;
        }
    }
    return true;
}

void TrainView::retire_sounds(Unit& unit) {
    shared_sound_.erase(unit.train->id());
    boardable_.erase(unit.train->id());
    for (auto& car : unit.cars) {
        drop_board_cab(car.key);
        // Its script goes with the car (each car reads its own): kept by its
        // address, the answers piled up all game and a new script there
        // would read another's (2026-12-21).
        if (car.script) script_squeals_.erase(car.script.get());
        if (car.sound) retired_sounds_.push_back(std::move(car.sound));
        if (car.cab_sound) retired_sounds_.push_back(std::move(car.cab_sound));
        for (auto& aux : car.aux_sounds)
            if (aux.instance) retired_sounds_.push_back(std::move(aux.instance));
    }
}

std::string TrainView::put_back(std::vector<PlacedTrain> saved, const std::string& source, const bool skip_broken) {
    std::erase_if(saved, [](const PlacedTrain& train) { return (!train.front && !train.rear) || train.cars.empty(); });
    if (saved.empty()) return tr("no trains to put on the track");
    // The driven train first; one at most.
    std::stable_partition(saved.begin(), saved.end(), [](const PlacedTrain& train) { return train.role == Role::driven; });
    for (std::size_t i = 1; i < saved.size(); ++i) {
        if (saved[i].role == Role::driven) saved[i].role = Role::standing;
    }
    // Every train built before the ones there now go: a broken file leaves them.
    std::vector<Unit> built;
    std::vector<std::size_t> built_from; // the saved train each was made from
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    std::size_t broken = 0;
    for (std::size_t i = 0; i < saved.size(); ++i) {
        const auto& train = saved[i];
        Unit unit;
        if (auto error = make_unit_from(train.name, train.cars, unit, stock, train.keys); !error.empty()) {
            // Its cars never were (a network game's stay its records').
            if (!network_game_) {
                std::set<std::uint32_t> held;
                for (const auto& u : units_)
                    for (const auto& car : u.cars) held.insert(car.key);
                for (const auto& made : built)
                    for (const auto& car : made.cars) held.insert(car.key);
                std::vector<std::uint32_t> unmade;
                for (const auto key : train.keys)
                    if (key != 0 && !held.contains(key)) unmade.push_back(key);
                if (!skip_broken)
                    for (const auto& made : built)
                        for (const auto& car : made.cars) unmade.push_back(car.key);
                release_cars(unmade);
            }
            if (!skip_broken) return error;
            std::cout << trf("%s: %s left out: %s", source.c_str(), train.name.c_str(), error.c_str()) << '\n';
            ++broken;
            continue;
        }
        unit.role = train.role;
        unit.tuning = train.tuning;
        unit.activity_id = train.activity_id;
        for (auto& car : unit.cars) car.activity_origin = train.activity_id;
        built.push_back(std::move(unit));
        built_from.push_back(i);
    }
    if (built.empty()) return trf("none of the %zu trains could be made (see openrts.log)", saved.size());
    set_engineer(false);
    std::vector<std::uint32_t> gone;
    for (auto& old : units_) {
        dispatcher_->clear(old.train->id());
        old.train->vacate();
        // Gone for good, unless a network game keeps them (its records).
        if (!network_game_)
            for (const auto& car : old.cars) gone.push_back(car.key);
    }
    units_.clear();
    release_cars(gone);
    driver_.reset();
    stock_ = std::move(stock);
    std::size_t skipped = 0;
    for (std::size_t i = 0; i < built.size(); ++i) {
        auto& unit = built[i];
        const auto& placed = saved[built_from[i]];
        simulation::TrackLocation where;
        if (placed.front) {
            where = *placed.front;
        } else {
            // The rear given: the front a train length ahead of it.
            simulation::TrackTraveller front(*network_, placed.rear->node, placed.rear->offset, placed.rear->forward);
            front.move(unit.train->length(), simulation::JunctionMode::plain, placement_owner);
            where = {.node = front.node(), .offset = front.offset(), .forward = front.forward()};
        }
        std::string error;
        if (!unit.train->place(*network_, where.node, where.offset, where.forward, &error)) {
            std::cout << source << ": " << unit.name << ": " << error << '\n';
            ++skipped;
            continue;
        }
        number_cars(unit);
        unit.settle();
        if (unit.role == Role::standing) unit.train->set_asleep(true);
        units_.push_back(std::move(unit));
    }
    if (units_.empty()) return tr("none of the saved trains fits on the track");
    for (std::size_t i = 1; i < units_.size(); ++i) attach_role(units_[i]);
    if (units_.front().role == Role::driven) {
        driver_ = simulation::attach_keyboard_driver(*units_.front().train);
        consist_ = units_.front().name;
    }
    fresh_train_ = true;
    attach_legacy();
    if (units_.front().role != Role::driven) attach_role(units_.front());
    pending_path_ = false;
    follow_id_ = 0;
    accumulator_ = 0.0;
    joints_ = junctions_ = coupler_breaks_ = derailments_ = 0;
    end_of_track_ = false;
    const auto& first = units_.front();
    std::cout << (first.role == Role::driven ? trf("%s: %zu trains put back, the first driven (%s)", source.c_str(), units_.size(), first.name.c_str())
                  : first.role == Role::ai   ? trf("%s: %zu trains put back, the first ai (%s)", source.c_str(), units_.size(), first.name.c_str())
                                             : trf("%s: %zu trains put back, the first standing (%s)", source.c_str(), units_.size(),
                                                   first.name.c_str()))
              << std::endl;
    if (skipped > 0 || broken > 0) {
        std::string problem;
        if (broken > 0) problem = trf("%zu trains could not be made: their stock is missing (see openrts.log)", broken);
        if (skipped > 0) problem += (problem.empty() ? "" : "; ") + trf("%zu of the saved trains did not fit on the track", skipped);
        return problem;
    }
    return {};
}

// ---------------------------------------------------------------------------
// A scenario's traffic and block points (docs/traffic.md)

namespace {

// The dispatcher's key of a scenario block point: its service (0: global) and number.
[[nodiscard]] std::uint32_t block_key(const std::uint32_t service, const std::int32_t point) {
    return (service << 16) | (static_cast<std::uint32_t>(point) & 0xFFFFu);
}

// `start` (s into the day) has come, the clock at `now`: within the 12
// hours after it (a scenario running over midnight).
[[nodiscard]] bool due(const double now, const double start) {
    return std::fmod(now - start + 86400.0 * 1.5, 86400.0) - 43200.0 >= 0.0;
}

} // namespace

std::vector<simulation::RouteBlock> TrainView::activity_blocks(const formats::ActivityService& service, const ActivityId train,
                                                                const simulation::TrainRoute& route) const {
    std::vector<simulation::RouteBlock> blocks;
    if (!activity_) return blocks;
    // On the NumPassed-th place where the path comes within 10 m of it.
    const auto place = [&](const formats::ActivityBlockPoint& point, const std::uint32_t owner, const bool quiet) {
        if (!point.location) return;
        const auto& p = *point.location;
        const simulation::TrackPoint target{.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z};
        const auto crossings = simulation::route_crossings(*network_, route, target, 10.0);
        const auto index = static_cast<std::size_t>((std::max)(point.passed, 0));
        if (index >= crossings.size()) {
            if (!quiet && !point.suppress_errors)
                std::cout << trf("activity: block point %u %d is not on the path of %s", owner, point.id, service.name.c_str()) << '\n';
            return;
        }
        blocks.push_back({.key = block_key(owner, point.id), .leg = crossings[index].leg, .distance = crossings[index].distance});
    };
    // PointAffects: a service's point the trains of it listed, a global one
    // the services listed; nothing listed: all.
    const auto affects = [](const std::vector<std::int32_t>& list, const std::uint32_t id) {
        return list.empty() || std::find(list.begin(), list.end(), static_cast<std::int32_t>(id)) != list.end();
    };
    for (const auto& point : service.block_points)
        if (affects(point.affects, train.second)) place(point, service.id, false);
    for (const auto& point : activity_->global_block_points)
        if (affects(point.affects, service.id)) place(point, 0, true);
    return blocks;
}

std::string TrainView::give_activity_path(Unit& unit, const formats::ActivityService& service) {
    const auto* path = find_activity_path(service.path);
    if (!path) return trf("no path %s", service.path.c_str());
    std::string error;
    auto plan = simulation::plan_from_path(*network_, *path, &error);
    if (!plan) return path->file + ": " + error;
    auto route = simulation::build_route(*network_, *plan);
    if (!route.ok()) return path->file + ": " + route.error;
    auto blocks = unit.activity_id ? activity_blocks(service, *unit.activity_id, route) : std::vector<simulation::RouteBlock>{};
    const auto id = unit.train->id();
    const auto count = blocks.size();
    dispatcher_->assign(id, std::move(*plan), std::move(route));
    dispatcher_->set_blocks(id, std::move(blocks));
    if (count > 0) std::cout << trf("activity: %s: %zu block points on its path", service.name.c_str(), count) << std::endl;
    if (!units_.empty() && &unit == &units_.front() && unit.role == Role::driven) set_timetable(unit, service);
    return {};
}

namespace {

// s into the day as RTS writes it (0x45CA30), wrapped into the day.
[[nodiscard]] std::string clock_text(std::int64_t seconds) {
    seconds %= 86400;
    if (seconds < 0) seconds += 86400;
    char text[16];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", static_cast<int>(seconds / 3600), static_cast<int>(seconds / 60 % 60),
                  static_cast<int>(seconds % 60));
    return text;
}

} // namespace

// The TrainSchedule of the unit's train in `service`, on its path (RTS
// 0x471B9C reads it with the path; a station not on it: message 0x4B unless
// SuppressErrors).
void TrainView::set_timetable(const Unit& unit, const formats::ActivityService& service) {
    timetable_ = {};
    timetable_hint_.reset();
    const auto* record = unit.activity_id ? service.train(unit.activity_id->second) : nullptr;
    const auto* route = dispatcher_->route(unit.train->id());
    if (!record || record->schedule.empty() || !route) return;
    std::vector<simulation::TimetableStop> stops;
    for (const auto& s : record->schedule) {
        stops.push_back({.station = s.station, .skipped = s.skipped, .passengers = s.passengers, .arrival = s.arrival, .departure = s.departure});
    }
    simulation::locate_stops(*network_, *route, stops);
    std::size_t found = 0;
    for (std::size_t k = 0; k < stops.size(); ++k) {
        const auto& stop = stops[k];
        if (stop.found) {
            ++found;
            const double boarding = stop.waiting > 0 ? stop.min_wait * stop.passengers / stop.waiting : stop.passengers;
            std::cout << trf("activity: timetable: %s %s - %s, leg %zu at %ld m, platform %ld m, boarding %ld s", stop.station.c_str(),
                             clock_text(stop.arrival).c_str(), clock_text(stop.departure).c_str(), stop.leg + 1,
                             static_cast<long>(stop.distance), static_cast<long>(stop.length), static_cast<long>(boarding))
                      << std::endl;
        } else if (!record->schedule[k].suppress_errors) {
            std::cout << trf("activity: timetable: station %s not found on the path", stop.station.c_str()) << std::endl;
        }
    }
    timetable_ = simulation::Timetable(std::move(stops), *route, record->timetable_tolerance.value_or(route_tolerance_), record->check_doors);
    timetable_service_ = service.name;
    timetable_train_ = record->id;
    timetable_owner_ = unit.train->id();
    std::cout << trf("activity: timetable of %s: %zu of %zu stops on its path", service.name.c_str(), found, record->schedule.size())
              << std::endl;
}

std::optional<simulation::TimetableTrain> TrainView::timetable_train(const Unit& unit) const {
    const auto* progress = dispatcher_->progress(unit.train->id());
    if (!progress || !progress->on_route) return std::nullopt;
    simulation::TimetableTrain result;
    result.leg = progress->leg;
    result.head = progress->head;
    result.length = unit.train->length();
    result.speed = static_cast<float>(std::abs(unit.train->speed()));
    // The cars from the leading end back.
    const auto& cars = unit.train->cars();
    double behind = 0.0;
    for (std::size_t k = 0; k < cars.size(); ++k) {
        const auto& car = cars[progress->front_leads ? k : cars.size() - 1 - k];
        const double length = car.definition ? car.definition->length : 0.0;
        if (k == 0) result.lead_car = length;
        const float room = car.definition ? car.definition->passenger_capacity : 0.0f;
        if (room > 0.0f) result.cars.emplace_back(behind + length * 0.5, room);
        behind += length;
    }
    // openRTS knows the doors of a train without DLLs (Y / U); a DLL's own
    // doors are not known here: open.
    result.doors_open = legacy_ || native_ || doors_open_[0] || doors_open_[1];
    return result;
}

// Ctrl+Num7 and the boarding's course (RTS 0x424488, 0x4FB1B4); the key's
// hint once the train stands at a stop ready for it.
void TrainView::update_timetable(const SceneInput& input, const float elapsed) {
    if (!timetable_.empty() && (units_.empty() || units_.front().train->id() != timetable_owner_)) timetable_ = {};
    if (timetable_.empty() || units_.empty() || units_.front().role != Role::driven) return;
    const auto train = timetable_train(units_.front());
    const auto now = static_cast<std::int32_t>(std::floor(day_time_));
    bool started = false;
    if (input.board) {
        const auto result = train ? timetable_.start_boarding(*train, now) : simulation::BoardingStart::no_stop;
        switch (result) {
        case simulation::BoardingStart::started: started = true; break;
        case simulation::BoardingStart::already: message_ = tr("Passengers are boarding train"); break;
        case simulation::BoardingStart::moving: message_ = tr("stop the train to start the boarding"); break;
        case simulation::BoardingStart::no_stop: message_ = tr("no stop of the timetable here (F6: the timetable)"); break;
        case simulation::BoardingStart::doors_closed: message_ = tr("Can't start boarding passengers. All the doors are closed."); break;
        }
    }
    if (train) timetable_.step(*train, elapsed, now);
    for (const auto& event : timetable_.take_events()) {
        const auto& stop = timetable_.stops()[event.stop];
        switch (event.kind) {
        case simulation::TimetableEventKind::boarding_started:
            message_ = trf("%s: passengers are boarding, %s", stop.station.c_str(),
                           clock_text(static_cast<std::int64_t>(std::ceil(timetable_.boarding_left()))).c_str());
            std::cout << trf("activity: timetable: boarding at %s from %s, %ld s", stop.station.c_str(), clock_text(now).c_str(),
                             static_cast<long>(std::ceil(timetable_.boarding_left())))
                      << std::endl;
            break;
        case simulation::TimetableEventKind::boarding_over:
            message_ = trf("%s: the boarding is over, the train may leave", stop.station.c_str());
            std::cout << trf("activity: timetable: boarding over at %s %s", stop.station.c_str(), clock_text(now).c_str()) << std::endl;
            break;
        case simulation::TimetableEventKind::left:
            // Ended at once: no passenger room at the platform.
            if (started && !event.done) {
                message_ = trf("%s: no passenger car at the platform", stop.station.c_str());
            } else if (!event.done) {
                message_ = trf("%s: the boarding stopped before it was over", stop.station.c_str());
            }
            std::cout << (event.done ? trf("activity: timetable: left %s %s", stop.station.c_str(), clock_text(now).c_str())
                                     : trf("activity: timetable: left %s %s (boarding not over)", stop.station.c_str(), clock_text(now).c_str()))
                      << std::endl;
            break;
        }
    }
    // Standing where the boarding can start, not started yet: the key, once a stop.
    if (train && !timetable_.boarding() && train->speed < 0.01f) {
        if (const auto at = timetable_.stop_at(*train); at && !timetable_.stops()[*at].arrived && timetable_hint_ != at) {
            const auto place = timetable_.place(*at, *train);
            if (place == simulation::StopPlace::in_place || place == simulation::StopPlace::covering) {
                timetable_hint_ = at;
                message_ = trf("%s: %s starts the boarding (F6: the timetable)", timetable_.stops()[*at].station.c_str(), board_key_name());
            }
        }
    }
}

std::string TrainView::timetable_report() const {
    if (timetable_.empty()) return "none";
    const auto train = units_.empty() ? std::nullopt : timetable_train(units_.front());
    std::string text = timetable_service_ + (train ? "" : " (off its path)");
    for (std::size_t k = 0; k < timetable_.stops().size(); ++k) {
        const auto& stop = timetable_.stops()[k];
        text += "\n  " + stop.station + " " + clock_text(stop.arrival) + " [" + (stop.arrived_at ? clock_text(*stop.arrived_at) : "-") + "] "
            + clock_text(stop.departure) + " [" + (stop.departed_at ? clock_text(*stop.departed_at) : "-") + "]";
        if (!stop.found) {
            text += " not on the path";
            continue;
        }
        if (train) text += " " + std::to_string(static_cast<long>(timetable_.distance(k, *train))) + " m";
        if (train) {
            const char* places[] = {"ahead", "partly", "in place", "covering", "passed"};
            text += std::string(" ") + places[static_cast<int>(timetable_.place(k, *train))];
        }
        if (timetable_.boarding() == k) text += ", boarding " + std::to_string(static_cast<long>(std::ceil(timetable_.boarding_left()))) + " s left";
        if (stop.departed) text += ", done";
    }
    if (train) {
        float room = 0.0f;
        for (const auto& car : train->cars) room += car.second;
        text += "\n  train " + std::to_string(static_cast<long>(train->length)) + " m, leg " + std::to_string(train->leg + 1) + " at "
            + std::to_string(static_cast<long>(train->head)) + " m, " + std::to_string(train->cars.size()) + " passenger cars, "
            + std::to_string(static_cast<long>(room)) + " seats";
    }
    return text;
}

// F6 in a scenario whose train has a timetable (RTS 0x466F70): the stops,
// their times as planned and as they were, the distance to each one not left
// yet, coloured as RTS colours them.
void TrainView::draw_timetable(const Unit& unit) {
#ifdef OPENRTS_HAS_IMGUI
    const auto now = static_cast<std::int32_t>(std::floor(day_time_));
    hud::heading(tr("Train schedule"));
    ImGui::Separator();
    ImGui::TextDisabled("%s", trf("Service \"%s\", train %u  %s", timetable_service_.c_str(), timetable_train_,
                                 clock_text(now).c_str())
                                 .c_str());
    ImGui::Separator();
    const auto train = timetable_train(unit);
    const auto& stops = timetable_.stops();
    const ImVec4 white{1.0f, 1.0f, 1.0f, 1.0f}, green{0.2f, 1.0f, 0.2f, 1.0f}, red{1.0f, 0.2f, 0.2f, 1.0f},
        yellow{1.0f, 0.9f, 0.1f, 1.0f}, lime{0.5f, 0.9f, 0.1f, 1.0f}, grey{0.6f, 0.6f, 0.6f, 1.0f};
    bool ready = false; // standing where the boarding of a stop not boarded yet can start
    if (ImGui::BeginTable("##timetable", 6, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn(tr("Station"));
        ImGui::TableSetupColumn(tr("Arrival"));
        ImGui::TableSetupColumn(tr("Actual"));
        ImGui::TableSetupColumn(tr("Departure"));
        ImGui::TableSetupColumn((std::string(tr("Actual")) + "##departure").c_str());
        ImGui::TableSetupColumn(tr("Distance"));
        ImGui::TableHeadersRow();
        for (std::size_t k = 0; k < stops.size(); ++k) {
            const auto& stop = stops[k];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (stop.found) {
                ImGui::TextUnformatted(stop.station.c_str());
            } else {
                ImGui::TextColored(grey, "%s", stop.station.c_str());
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(clock_text(stop.arrival).c_str());
            ImGui::TableNextColumn();
            if (stop.arrived_at) ImGui::TextColored(timetable_.arrived_on_time(stop) ? green : red, "%s", clock_text(*stop.arrived_at).c_str());
            ImGui::TableNextColumn();
            // The last stop's 00:00:00: the run ends there.
            const bool end = k + 1 == stops.size() && stop.departure == 0;
            ImGui::TextUnformatted(end ? "-" : clock_text(stop.departure).c_str());
            ImGui::TableNextColumn();
            if (stop.departed && stop.departed_at) {
                ImGui::TextColored(simulation::Timetable::left_on_time(stop) || end ? green : red, "%s", clock_text(*stop.departed_at).c_str());
            } else if (timetable_.boarding() == k) {
                const auto left = clock_text(static_cast<std::int64_t>(std::ceil(timetable_.boarding_left())));
                ImGui::TextColored(yellow, "%s", trf("in %s", left.c_str()).c_str());
            } else if (stop.arrived && stop.departed_at) {
                // Left before the boarding was over (RTS keeps such a stop open).
                ImGui::TextColored(red, "%s", clock_text(*stop.departed_at).c_str());
            }
            ImGui::TableNextColumn();
            if (!stop.found) {
                ImGui::TextColored(grey, "%s", tr("not on the path"));
            } else if (!stop.departed && train) {
                const double d = timetable_.distance(k, *train);
                char text[32];
                std::snprintf(text, sizeof text, std::abs(d) >= 1000.0 ? tr("%.2f km") : tr("%.0f m"), std::abs(d) >= 1000.0 ? d / 1000.0 : d);
                const auto place = timetable_.place(k, *train);
                const auto colour = place == simulation::StopPlace::passed ? red
                    : place == simulation::StopPlace::ahead                ? white
                    : place == simulation::StopPlace::in_place             ? green
                    : place == simulation::StopPlace::covering             ? lime
                                                                           : yellow;
                ImGui::TextColored(colour, "%s", text);
                if (!stop.arrived && train->speed < 0.01f
                    && (place == simulation::StopPlace::in_place || place == simulation::StopPlace::covering))
                    ready = true;
            }
        }
        ImGui::EndTable();
    }
    if (!train) ImGui::TextColored(grey, "%s", tr("the train is off its path"));
    if (timetable_.boarding() && timetable_.boarding_left() > 0.0f) {
        ImGui::TextColored(ImVec4(0.8f, 0.4f, 0.4f, 1.0f), "%s", tr("Passengers are boarding train"));
    } else if (ready) {
        ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.9f, 1.0f), "%s", trf("[Press \"%s\" to start boarding passengers]", board_key_name()).c_str());
    }
#else
    (void)unit;
#endif
}

bool TrainView::traffic_place_taken(const simulation::Train& train) const {
    const auto mine = train.car_centres();
    for (const auto& unit : units_) {
        if (!unit.train->placed() || unit.train.get() == &train) continue;
        const auto theirs = unit.train->car_centres();
        for (std::size_t i = 0; i < mine.size(); ++i) {
            for (std::size_t j = 0; j < theirs.size(); ++j) {
                if (mine[i].node() != theirs[j].node()) continue;
                const double reach = (train.cars()[i].definition->length + unit.train->cars()[j].definition->length) * 0.5;
                if (std::abs(mine[i].offset() - theirs[j].offset()) < reach) return true;
            }
        }
    }
    return false;
}

// RTS 0x4EF740 for a scenario's traffic train: its consist at its path's
// start (TrainStartOffset further on), its speeds and rates from the
// scenario (without a positive maximum speed and acceleration RTS does not
// place it, message 0x88), its path reserved at once.
void TrainView::start_traffic(TrafficPlan& plan) {
    plan.started = true; // tried: a failure is not retried
    const auto* service = activity_ ? activity_->service(plan.id.first) : nullptr;
    const auto* train = service ? service->train(plan.id.second) : nullptr;
    if (!train) return;
    const auto fail = [&](const std::string& why) {
        std::cout << trf("activity: traffic %s (%s): %s", service->name.c_str(), train->consist.c_str(), why.c_str()) << std::endl;
    };
    simulation::TrafficSettings settings;
    settings.max_speed = train->max_speed.value_or(0.0f);
    settings.acceleration = train->acceleration.value_or(0.0f);
    settings.deceleration = train->deceleration.value_or(0.0f);
    settings.efficiency = train->efficiency;
    settings.finish_speed = train->finish_speed;
    settings.route_limit = limits_->route_limit();
    settings.ignore_signals = train->flag("IGNORE_SIGNALS");
    settings.ignore_speed_limits = train->flag("IGNORE_SPEED_LIMITS");
    if (activity_->traffic_limits) {
        settings.curve_limits.clear();
        for (const auto& limit : *activity_->traffic_limits) settings.curve_limits.push_back({.radius = limit.radius, .speed = limit.speed});
    }
    if (const auto problem = settings.problem(); !problem.empty()) return fail(problem);
    const auto* path = find_activity_path(service->path);
    if (!path) return fail(trf("no path %s", service->path.c_str()));
    const auto rear = path_rear(*path);
    if (!rear) return fail(tr("no track at its path's start"));
    auto consist = activity_consist(train->consist).value_or(formats::ConsistDefinition{});
    if (consist.entries.empty() && consist.error.empty()) consist = formats::load_consist(*vfs_, train->consist);
    if (!consist.ok() || consist.entries.empty())
        return fail(trf("consist: %s", consist.error.empty() ? tr("no cars") : consist.error.c_str()));
    Unit unit;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    if (auto error = make_unit_from(train->consist, consist.entries, unit, stock); !error.empty()) return fail(error);
    simulation::TrackTraveller back(*network_, rear->node, rear->offset, rear->forward);
    if (train->start_offset > 0.0f) back.move(train->start_offset, simulation::JunctionMode::plain, placement_owner);
    auto front = back;
    front.move(unit.train->length(), simulation::JunctionMode::plain, placement_owner);
    std::string error;
    if (!unit.train->place(*network_, front.node(), front.offset(), front.forward(), &error)) return fail(error);
    // Its place taken: CHECK_IF_BUSY waits for it to clear (till the remove
    // time), else the start fails (activity.pdf).
    if (traffic_place_taken(*unit.train)) {
        unit.train->vacate();
        if (service->flag("CHECK_IF_BUSY")) {
            plan.started = false;
            if (!plan.waiting) fail(tr("its place is taken; waiting for it to clear"));
            plan.waiting = true;
            return;
        }
        return fail(tr("its place is taken"));
    }
    for (auto& definition : stock) stock_.push_back(std::move(definition));
    number_cars(unit);
    unit.role = Role::ai;
    unit.activity_id = plan.id;
    for (auto& car : unit.cars) car.activity_origin = plan.id;
    for (const auto& group : train->wagon_groups) apply_wagon_group(unit, group); // RTS 0x4EF740 -> 0x4FA374
    if (!train->service_type.empty()) unit.category = simulation::category_from_cars(lower(train->service_type) == "freight");
    unit.traffic_settings = settings;
    unit.scenario_traffic = true;
    // FinishSpeed: removed at the end whatever the flags say.
    unit.remove_at_end = !service->flag("NO_REMOVE") || train->finish_speed > 0.0f;
    unit.force_removal = service->flag("FORCE_REMOVAL") || train->finish_speed > 0.0f;
    unit.remove_time = train->remove_time;
    unit.settle();
    units_.push_back(std::move(unit));
    auto& placed = units_.back();
    attach_role(placed);
    if (const auto problem = give_activity_path(placed, *service); !problem.empty()) fail(problem);
    if (train->startup_speed > 0.0f) placed.train->add_velocity(train->startup_speed);
    traffic_started_.push_back(plan.id);
    std::cout << trf("activity: traffic %s (%s, %zu cars) on its path", service->name.c_str(), train->consist.c_str(), placed.cars.size())
              << std::endl;
}

void TrainView::activity_spawn_train(const std::uint32_t service, const std::uint32_t train) {
    for (auto& plan : traffic_plans_) {
        if (plan.id.first != service || plan.id.second != train || plan.started) continue;
        plan.on_spawn = false;
        plan.start = static_cast<std::int32_t>(day_time_);
        start_traffic(plan);
        return;
    }
    std::cout << trf("activity: spawn train %u %u: no traffic train waiting for it", service, train) << std::endl;
}

void TrainView::update_traffic() {
    if (!activity_ || units_.empty()) return;
    const double now = day_time_;
    for (auto& plan : traffic_plans_) {
        if (plan.started || plan.on_spawn || !due(now, plan.start)) continue;
        // ChangeServiceStartupType NONE: its trains wait till it starts again.
        if (services_held_.contains(plan.id.first)) continue;
        if (plan.remove && due(now, *plan.remove)) {
            plan.started = true; // its time is over before it could start
            continue;
        }
        start_traffic(plan);
    }
    // Block points releasing themselves: at their time, when such a train
    // reaches them (it stands at its way's end before them), or when its
    // way is reserved up to them.
    for (auto& block : activity_block_list_) {
        if (block.released) continue;
        const auto key = block_key(block.service, block.point->id);
        if (!dispatcher_->block_enabled(key)) continue;
        const auto& point = *block.point;
        bool release = point.release_time && due(now, *point.release_time);
        const auto matches = [&](const std::pair<std::int32_t, std::int32_t>& who, const Unit& unit) {
            if (!unit.activity_id) return false;
            const std::int32_t service = who.first == -2 ? static_cast<std::int32_t>(block.service) : who.first;
            return (service < 0 || unit.activity_id->first == static_cast<std::uint32_t>(service))
                && (who.second < 0 || unit.activity_id->second == static_cast<std::uint32_t>(who.second));
        };
        if (!release && (point.release_on_reach || point.release_on_approach)) {
            for (const auto& unit : units_) {
                const auto id = unit.train->id();
                const auto* blocks = dispatcher_->blocks(id);
                const auto* progress = dispatcher_->progress(id);
                if (!blocks || !progress || !progress->on_route) continue;
                for (const auto& b : *blocks) {
                    if (b.key != key || b.leg != progress->leg) continue;
                    if (point.release_on_reach && matches(*point.release_on_reach, unit)
                        && progress->head >= b.distance - simulation::traffic_stop_margin - 5.0)
                        release = true;
                    if (point.release_on_approach && matches(*point.release_on_approach, unit) && progress->blocked_point == key)
                        release = true;
                }
            }
        }
        if (release) {
            dispatcher_->enable_block(key, false);
            block.released = true;
            std::cout << trf("activity: block point %u %d released by its condition", block.service, point.id) << std::endl;
        }
    }
    // The log: where the traffic is, once a minute of game time.
    if (std::abs(now - traffic_logged_) >= 60.0) {
        traffic_logged_ = now;
        for (const auto& unit : units_) {
            if (!unit.scenario_traffic || !unit.activity_id) continue;
            const auto* progress = dispatcher_->progress(unit.train->id());
            const auto* route = dispatcher_->route(unit.train->id());
            std::string line = trf("traffic %u %u (train %llu): %.1f m/s", unit.activity_id->first, unit.activity_id->second,
                                   static_cast<unsigned long long>(unit.train->id()), static_cast<double>(std::abs(unit.train->speed())));
            if (progress && route && progress->on_route) {
                line += trf(", leg %zu/%zu at %.1f of %.1f m, way to %.1f", progress->leg + 1, route->legs.size(), progress->head,
                            route->legs[progress->leg].length(), progress->authority);
                if (progress->blocked_point)
                    line += trf(", held by block point %u %u", *progress->blocked_point >> 16, *progress->blocked_point & 0xFFFFu);
                else if (progress->blocked_at)
                    line += progress->blocked_by ? trf(", junction %u taken by train %llu", *progress->blocked_at,
                                                       static_cast<unsigned long long>(progress->blocked_by))
                                                 : trf(", junction %u taken", *progress->blocked_at);
                if (progress->finished) line += tr(", at its end");
            } else {
                line += tr(", off its path");
            }
            std::cout << line << std::endl;
        }
    }
    // Traffic at its path's end or its remove time goes: one a frame, and
    // without FORCE_REMOVAL only 1 km or more from the player's train (RTS:
    // "not near the player", the distance UNKNOWN).
    for (std::size_t u = 1; u < units_.size(); ++u) {
        auto& unit = units_[u];
        if (!unit.scenario_traffic || !unit.activity_id) continue;
        const auto id = unit.train->id();
        const auto* progress = dispatcher_->progress(id);
        const auto* route = dispatcher_->route(id);
        bool at_end = progress && progress->finished;
        if (!at_end && progress && route && progress->on_route && unit.traffic && unit.traffic->settings().finish_speed > 0.0f
            && progress->leg + 1 >= route->legs.size() && progress->head >= route->legs[progress->leg].length() - 1.0)
            at_end = true;
        const bool over = unit.remove_time && due(now, *unit.remove_time);
        if (!(at_end && unit.remove_at_end) && !over) continue;
        if (!unit.force_removal && distance_to_player(unit) < 1000.0f) continue;
        std::cout << (over ? trf("activity: traffic %u %u (%s) removed at its remove time", unit.activity_id->first, unit.activity_id->second,
                                 unit.name.c_str())
                           : trf("activity: traffic %u %u (%s) removed at its path's end", unit.activity_id->first, unit.activity_id->second,
                                 unit.name.c_str()))
                  << std::endl;
        (void)remove(id);
        break;
    }
}

void TrainView::activity_block_point(const std::uint32_t service, const std::int32_t point, const bool enabled, const double distance) {
    std::size_t count = 0;
    for (const auto& block : activity_block_list_) {
        if (block.service != service || (point >= 0 && block.point->id != point)) continue;
        const double no_return = enabled && activity_ ? (std::max)(distance, static_cast<double>(activity_->no_return)) : 0.0;
        dispatcher_->enable_block(block_key(block.service, block.point->id), enabled, no_return);
        ++count;
    }
    if (count == 0) std::cout << trf("activity: no block point %u %d", service, point) << std::endl;
}

void TrainView::activity_modify_velocity(const ActivityId train, const float speed, const float acceleration, const float deceleration) {
    for (auto& unit : units_) {
        if (unit.activity_id != train || !unit.traffic) continue;
        auto& settings = unit.traffic->settings();
        if (speed > 0.0f) settings.max_speed = speed;
        if (acceleration > 0.0f) settings.acceleration = acceleration;
        if (deceleration > 0.0f) settings.deceleration = deceleration;
        unit.traffic_settings = settings;
    }
}

void TrainView::activity_wait_here(const ActivityId train, const double time) {
    for (auto& unit : units_) {
        if (unit.activity_id == train && unit.traffic) unit.wait_here = time > 0.0 ? time : std::numeric_limits<double>::infinity();
    }
}

std::optional<formats::ConsistDefinition> TrainView::activity_consist(const std::string_view name) const {
    if (!activity_folder_ || name.empty() || name.find('/') != std::string_view::npos || name.find('\\') != std::string_view::npos)
        return std::nullopt;
    auto stem = std::string(name);
    if (stem.size() > 4 && core::fold_case(stem.substr(stem.size() - 4)) == ".con") stem.resize(stem.size() - 4);
    const auto path = activity_folder_->resolve(stem + ".con");
    if (!path || !assets::exists(*vfs_, *path)) return std::nullopt;
    std::string error;
    const auto bytes = vfs_->read(*path, &error);
    if (!bytes) return formats::ConsistDefinition{.name = stem, .error = error};
    auto consist = formats::parse_consist(*bytes);
    if (consist.name.empty()) consist.name = stem;
    return consist;
}

const formats::TrainPath* TrainView::find_activity_path(const std::string_view name) const {
    if (name.empty()) return nullptr;
    const auto wanted = lower(std::string(name));
    for (const auto& path : activity_paths_) {
        if (lower(path.file) == wanted || lower(path.id) == wanted || lower(path.name) == wanted) return &path;
    }
    return find_path(name);
}

// RTS scenarios (docs/activities.md): the trains of the player's service
// and of the standing services; traffic services are not run yet.
std::string TrainView::start_activity(const formats::Activity& activity, const core::VirtualPath& folder) {
    activity_folder_ = folder;
    activity_paths_ = formats::load_train_paths_in(*vfs_, folder);
    std::erase_if(activity_paths_, [](const formats::TrainPath& path) { return !path.ok(); });
    const auto to_route = [](const formats::ActivityPoint& p) {
        return formats::RoutePosition{.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z};
    };
    std::vector<PlacedTrain> trains;
    std::size_t traffic = 0, later = 0, unplaced = 0;
    traffic_plans_.clear();
    traffic_started_.clear();
    activity_block_list_.clear();
    const auto add = [&](const formats::ActivityService& service, const formats::ActivityTrain& train, const Role role,
                         const std::optional<simulation::TrackLocation>& rear) {
        auto consist = activity_consist(train.consist).value_or(formats::ConsistDefinition{});
        if (consist.entries.empty() && consist.error.empty()) consist = formats::load_consist(*vfs_, train.consist);
        if (!consist.ok() || consist.entries.empty()) {
            std::cout << trf("activity: %s: consist %s: %s", service.name.c_str(), train.consist.c_str(),
                             consist.error.empty() ? tr("no cars") : consist.error.c_str())
                      << '\n';
            ++unplaced;
            return;
        }
        if (!rear) {
            std::cout << trf("activity: %s (%s): no track at its place", service.name.c_str(), train.consist.c_str()) << '\n';
            ++unplaced;
            return;
        }
        PlacedTrain placed;
        placed.name = train.consist;
        placed.role = role;
        placed.rear = rear;
        placed.activity_id = std::pair{service.id, train.id};
        placed.cars = std::move(consist.entries);
        trains.push_back(std::move(placed));
    };
    const auto* player = activity.player_service();
    // The trains a SpawnTrain outcome starts (ServiceID TrainID).
    std::set<std::pair<std::uint32_t, std::uint32_t>> spawned;
    {
        const auto collect = [&](const std::uint32_t own, const formats::ActivityEvent& event) {
            for (const auto& o : event.outcomes) {
                if (lower(o.name) != "spawntrain" || o.values.empty()) continue;
                const long first = std::strtol(o.values[0].c_str(), nullptr, 10);
                const auto service = first == -2 ? own : static_cast<std::uint32_t>(first < 0 ? 0 : first);
                const auto train = o.values.size() > 1 ? static_cast<std::uint32_t>(std::strtoul(o.values[1].c_str(), nullptr, 10)) : 1u;
                spawned.insert({service, train});
            }
        };
        for (const auto& event : activity.global_events) collect(0, event);
        for (const auto& each : activity.services)
            for (const auto& event : each.events) collect(each.id, event);
    }
    for (const auto& service : activity.services) {
        if (&service == player) {
            const auto* train = activity.player_train ? service.train(activity.player_train->train) : nullptr;
            if (!train && !service.trains.empty()) train = &service.trains.front();
            if (!train) continue;
            std::optional<simulation::TrackLocation> rear;
            if (train->start && train->heading) {
                rear = placement_rear(to_route(*train->start), to_route(*train->heading));
            } else if (const auto* path = find_activity_path(service.path)) {
                rear = path_rear(*path);
            } else {
                std::cout << trf("activity: %s: no path %s", service.name.c_str(), service.path.c_str()) << '\n';
            }
            add(service, *train, Role::driven, rear);
        } else if (service.type == formats::ActivityServiceType::standing) {
            for (const auto& train : service.trains) {
                add(service, train, Role::standing,
                    train.start && train.heading ? placement_rear(to_route(*train.start), to_route(*train.heading)) : std::nullopt);
            }
        } else if (service.type == formats::ActivityServiceType::traffic) {
            // ServiceStarts NONE: started by hand or by the events (not run
            // yet); SINGLE (and for now SERIAL): each train at its time, the
            // scenario's start without one.
            if (lower(service.starts) == "none") {
                ++later;
                continue;
            }
            if (lower(service.starts) == "serial") std::cout << trf("activity: %s: SERIAL starts as SINGLE", service.name.c_str()) << '\n';
            for (const auto& train : service.trains) {
                // Without a TrainStartTime and named by a SpawnTrain: it
                // waits for that event (testers 2026-11-21: "Наливной до
                // Чернышевска"'s freight trains all started at 5:00 and
                // their events called the player before he had reported).
                const bool on_spawn = !train.start_time && spawned.contains({service.id, train.id});
                traffic_plans_.push_back({.id = {service.id, train.id},
                                          .start = train.start_time.value_or(activity.start_time),
                                          .remove = train.remove_time,
                                          .on_spawn = on_spawn});
                ++traffic;
            }
        } else {
            ++later;
        }
    }
    std::cout << trf("activity: \"%s\": %zu trains to put on the track, %zu without a consist or a place; %zu traffic trains to start at "
                     "their times, %zu other services (the player's later ones)",
                     activity.name.c_str(), trains.size(), unplaced, traffic, later)
              << std::endl;
    // The block points, at their first states.
    for (const auto& service : activity.services)
        for (const auto& point : service.block_points) activity_block_list_.push_back({.service = service.id, .point = &point});
    for (const auto& point : activity.global_block_points) activity_block_list_.push_back({.service = 0, .point = &point});
    for (const auto& block : activity_block_list_)
        dispatcher_->enable_block((block.service << 16) | (static_cast<std::uint32_t>(block.point->id) & 0xFFFFu), block.point->enabled);
    if (trains.empty()) return tr("none of the scenario's trains could be put on the track (see openrts.log)");
    // The player's train starts as its TrainState says (the DLLs' Init),
    // unless the launch chose (--start): without one RTS leaves 0, cold, for
    // a PLAYER service (0x471B9C; 0x4EF740 raises no pantograph then).
    const auto record = [&](const std::pair<std::uint32_t, std::uint32_t>& id) -> const formats::ActivityTrain* {
        for (const auto& service : activity.services)
            if (service.id == id.first) return service.train(id.second);
        return nullptr;
    };
    if (start_state_ < 0 && player) {
        const auto* train = activity.player_train ? player->train(activity.player_train->train) : nullptr;
        if (!train && !player->trains.empty()) train = &player->trains.front();
        if (train) {
            start_state_ = train->state.value_or(player->type == formats::ActivityServiceType::traffic ? 2 : 0);
            pantographs_down_ = start_state_ == 0;
            const char* given = train->state ? "" : tr("not given, ");
            std::cout << (start_state_ == 0   ? trf("activity: the player's train starts cold (TrainState %s%d)", given, start_state_)
                          : start_state_ == 1 ? trf("activity: the player's train starts on (TrainState %s%d)", given, start_state_)
                                              : trf("activity: the player's train starts running (TrainState %s%d)", given, start_state_))
                      << std::endl;
        }
    }
    auto error = put_back(std::move(trains), tr("activity"), true);
    // Each train's WagonParameters (RTS 0x4EF740 -> 0x4FA374): chocks,
    // hoses, end cocks, handbrakes as the scenario sets them.
    std::size_t groups = 0;
    std::set<std::string> other;
    for (auto& unit : units_) {
        if (!unit.activity_id) continue;
        const auto* train = record(*unit.activity_id);
        if (!train) continue;
        for (const auto& group : train->wagon_groups) {
            apply_wagon_group(unit, group);
            ++groups;
            other.insert(group.other.begin(), group.other.end());
        }
    }
    if (groups > 0) std::cout << trf("activity: %zu wagon groups set on the trains", groups) << std::endl;
    for (const auto& key : other) std::cout << trf("activity: WagonParameters %s not run yet", key.c_str()) << std::endl;
    if (units_.empty() || units_.front().role != Role::driven) {
        const auto problem = std::string(tr("the player's train could not be made (see openrts.log)"));
        return error.empty() ? problem : problem + "; " + error;
    }
    // The player's train on its service's path: the dispatcher reserves it
    // and sets its junctions, its block points hold it (RTS).
    if (player && !player->path.empty()) {
        if (const auto problem = give_activity_path(units_.front(), *player); !problem.empty())
            std::cout << trf("activity: the player's path: %s", problem.c_str()) << std::endl;
    }
    // The scenario's sounds (StaticObjects SOUND, SoundType WAGON) on their
    // cars, found by their IDs (the train they start in, the consist UiD).
    for (std::size_t k = 0; k < activity.objects.size(); ++k) {
        const auto& object = activity.objects[k];
        if (lower(object.type) != "sound" || object.file.empty()) continue;
        unsigned s = 0, t = 0, n = 0;
        {
            char* end = nullptr;
            s = static_cast<unsigned>(std::strtoul(object.wagon_id.c_str(), &end, 10));
            if (end && *end == '-') t = static_cast<unsigned>(std::strtoul(end + 1, &end, 10));
            if (end && *end == '-') n = static_cast<unsigned>(std::strtoul(end + 1, &end, 10));
        }
        const auto path = object.location == 1 ? folder.resolve(object.file) : route_.resolve("SOUND/" + object.file);
        bool hung = false;
        for (auto& unit : units_) {
            for (auto& car : unit.cars) {
                if (hung || car.activity_origin != std::pair<std::uint32_t, std::uint32_t>{s, t} || car.uid != n || !path) continue;
                car.activity_sounds.push_back({.object = static_cast<std::int32_t>(k), .path = *path});
                hung = true;
            }
        }
        if (!hung)
            std::cout << trf("activity: sound object %zu (%s): no car %s", k, object.file.c_str(), object.wagon_id.c_str()) << '\n';
    }
    // Where the player starts: in the train the header names (its cab for
    // the area CABIN), else on foot where it says, else beside the cab car
    // (RTS's default, 0x42F4A4).
    if (activity.player_train) {
        set_start_view(core::fold_case(activity.player_train->area) == "cabin" ? StartView::cab : StartView::car);
    } else if (activity.player_position) {
        start_point_ = to_route(*activity.player_position);
        set_start_view(StartView::position);
    } else {
        set_start_view(StartView::car);
    }
    return error;
}

void TrainView::apply_start_view(ViewerCamera& camera) {
    const auto view = std::exchange(start_view_, StartView::none);
    const auto& unit = units_.front();
    const auto report = [&] {
        if (engineer_.inside()) {
            std::cout << (engineer_.mode() == Engineer::Mode::seated
                              ? trf("start: cab, engineer seated in chair %zu of car %zu", engineer_.chair(), engineer_car_ + 1)
                              : trf("start: cab, engineer on foot by chair %zu of car %zu", engineer_.chair(), engineer_car_ + 1))
                      << std::endl;
            return;
        }
        const auto head = local(unit.current.front().front);
        const auto eye = camera.eye();
        std::cout << (view == StartView::cab        ? tr("start: cab")
                      : view == StartView::car      ? tr("start: car")
                      : view == StartView::position ? tr("start: position")
                                                    : tr("start: above"))
                  << (engineer_.mode() == Engineer::Mode::seated    ? tr(", engineer seated")
                      : engineer_.mode() == Engineer::Mode::outside ? tr(", engineer outside")
                      : engineer_.active()                          ? tr(", engineer standing")
                                                                    : tr(", engineer off"))
                  << trf(", eye %g m from the train's head, %g m above it", static_cast<double>(glm::length(eye - head)),
                         static_cast<double>(eye.y - head.y))
                  << std::endl;
    };
    if (unit.current.empty()) return;
    // The car the player starts at: the cab's, else the first.
    const std::size_t index = cab_car_ < unit.cars.size() ? cab_car_ : 0;
    const glm::vec3 front = local(unit.current[index].front);
    const glm::vec3 rear = local(unit.current[index].rear);
    glm::vec3 forward{front.x - rear.x, 0.0f, front.z - rear.z};
    forward = glm::length(forward) > 1e-3f ? glm::normalize(forward) : glm::vec3{0.0f, 0.0f, 1.0f};
    // Scene coordinates are MSTS's (left-handed): the car's left as its driver sees it.
    const glm::vec3 left = glm::normalize(glm::cross(forward, glm::vec3{0.0f, 1.0f, 0.0f}));
    const auto look = [&camera](const glm::vec3& direction) {
        const auto d = glm::normalize(direction);
        camera.yaw = std::atan2(-d.x, -d.z);
        camera.pitch = std::asin(std::clamp(-d.y, -1.0f, 1.0f));
    };
    follow_ = false;
    if (view == StartView::cab && cab_) {
        set_engineer(true);
        report();
        return;
    }
    if (view == StartView::position && start_point_) {
        // A scenario's start outside the trains (PlayerStartPosition): on
        // the ground there, facing the cab car.
        glm::vec3 feet = local(*start_point_);
        if (const auto ground = ground_height(feet)) feet.y = *ground;
        const glm::vec3 toward{front.x - feet.x, 0.0f, front.z - feet.z};
        look(glm::length(toward) > 1e-3f ? toward : forward);
        camera.fly = true;
        if (cab_) {
            set_engineer(true);
            engineer_.stand_outside(feet);
            camera.position = feet + glm::vec3{0.0f, engineer_.eye_height(), 0.0f};
        } else {
            camera.position = feet + glm::vec3{0.0f, 1.7f, 0.0f};
        }
        camera.target = camera.position + camera.forward() * camera.distance;
        report();
        return;
    }
    if (view == StartView::car || view == StartView::cab) {
        // RTS (0x42F4A4, an activity's default start): 2 m off the car's
        // left side at its front end, on the ground.
        const auto* definition = unit.cars[index].definition;
        const float half_width = definition && definition->width > 0.0f ? definition->width * 0.5f : 1.6f;
        glm::vec3 feet = front + left * (half_width + 2.0f);
        if (const auto ground = ground_height(feet)) feet.y = *ground;
        look(forward);
        camera.fly = true;
        if (cab_) {
            set_engineer(true);
            engineer_.stand_outside(feet);
            camera.position = feet + glm::vec3{0.0f, engineer_.eye_height(), 0.0f};
        } else {
            camera.position = feet + glm::vec3{0.0f, 1.7f, 0.0f};
        }
        camera.target = camera.position + camera.forward() * camera.distance;
        report();
        return;
    }
    if (view == StartView::above) {
        // Behind and above the train's head, looking down onto it.
        const glm::vec3 head = local(unit.current.front().front);
        camera.fly = true;
        camera.position = head - forward * 35.0f + left * 12.0f + glm::vec3{0.0f, 22.0f, 0.0f};
        look(head - forward * 12.0f - camera.position);
        camera.target = camera.position + camera.forward() * camera.distance;
        report();
    }
}

std::string TrainView::save_path(const std::uint64_t id, const std::string& name) {
    const auto* plan = dispatcher_->plan(id);
    const auto* route = dispatcher_->route(id);
    if (!plan || !route) return "the train has no path";
    std::string clean;
    for (const char c : name) clean += (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') ? '_' : c;
    if (clean.empty()) return "give the path a name";
    auto path = simulation::path_from_route(*network_, *plan, *route);
    path.id = path.name = clean;
    const auto folder = user_path_folder();
    std::error_code fs_error;
    std::filesystem::create_directories(folder, fs_error);
    const auto file = folder / std::filesystem::path(std::u8string(clean.begin(), clean.end())).replace_extension(".pat");
    std::ofstream output(file, std::ios::binary);
    if (!output) return "cannot write " + core::path_text(file);
    const auto bytes = formats::write_train_path(path);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    load_user_paths();
    return {};
}

// The car view (openRTS, not RTS: RTS's camera is the engineer's): F3
// orbits the shown train's first car, again its last, again back to the
// camera as it was. The wheel brings the camera nearer, Ctrl and the wheel
// zoom; the train goes on being driven from the cab's keys.
std::size_t TrainView::car_view_index(const Unit& unit) const {
    if (unit.cars.empty()) return 0;
    if (car_view_ == CarView::head) return 0;
    if (car_view_ == CarView::tail) return unit.cars.size() - 1;
    return (std::min)(car_view_car_, unit.cars.size() - 1);
}

void TrainView::car_view_key(ViewerCamera& camera) {
    if (console_) return;
    const Unit* unit = follow_id_ != 0 ? find_unit(follow_id_) : nullptr;
    if (!unit && !units_.empty()) unit = &units_.front();
    if (!unit || unit->current.empty() || unit->cars.empty()) return;
    const auto heading_of = [&](const std::size_t i) {
        const auto here = pose(*unit, i);
        const glm::vec3 along = here.front - here.rear;
        return std::atan2(along.x, along.z);
    };
    const auto before = car_view_;
    if (before != CarView::off) {
        // The car left: its distance, zoom and angle kept for next time.
        const std::size_t i = car_view_index(*unit);
        car_view_memory_[unit->cars[i].key] = {.yaw_from_heading = camera.yaw - heading_of(i),
                                               .pitch = camera.pitch,
                                               .distance = camera.distance,
                                               .zoom = camera.zoom_target};
    }
    // F3's three states, in the order the request names them: the tail, the
    // head, then the cab (the camera as it was). A single car has no head to
    // show beside its tail, so the second press goes back to the cab.
    if (before == CarView::off) car_view_tail_first_ = true;
    const auto first = car_view_tail_first_ ? CarView::tail : CarView::head;
    const auto second = car_view_tail_first_ ? CarView::head : CarView::tail;
    car_view_ = before == CarView::off ? first : before == first ? second : CarView::off;
    if (car_view_ == second && unit->cars.size() < 2) car_view_ = CarView::off;
    if (before == CarView::off) {
        person_camera_ = camera;
        follow_ = false;
    }
    if (car_view_ == CarView::off) {
        camera = person_camera_;
        camera.set_zoom(1.0f);
        say(tr("normal view"));
        return;
    }
    const std::size_t i = car_view_index(*unit);
    const auto here = pose(*unit, i);
    glm::vec3 forward = here.front - here.rear;
    forward.y = 0.0f;
    forward = glm::length(forward) > 0.01f ? glm::normalize(forward) : glm::vec3{0.0f, 0.0f, 1.0f};
    const glm::vec3 side{forward.z, 0.0f, -forward.x};
    // The first car seen from ahead and aside, the last from behind.
    const glm::vec3 towards_eye = glm::normalize((car_view_ == CarView::tail ? -forward : forward) + side * 0.6f);
    const float length = unit->cars[i].definition ? unit->cars[i].definition->length : 20.0f;
    camera.yaw = std::atan2(towards_eye.x, towards_eye.z);
    camera.pitch = 0.2f;
    camera.distance = std::clamp(length * 1.2f, 15.0f, 50.0f);
    camera.set_zoom(1.0f);
    if (const auto kept = car_view_memory_.find(unit->cars[i].key); kept != car_view_memory_.end()) {
        camera.yaw = heading_of(i) + kept->second.yaw_from_heading;
        camera.pitch = kept->second.pitch;
        camera.distance = kept->second.distance;
        camera.set_zoom(kept->second.zoom);
    }
    update_car_view(camera);
    say(car_view_ == CarView::head ? tr("view from the first car")
        : car_view_ == CarView::tail ? tr("view from the last car")
                                     : tr("view from the car"));
}

void TrainView::focus_car_at(const glm::vec3& eye, const glm::mat4& view_projection, const glm::vec2 aim, ViewerCamera& camera) {
    const auto best = pick_car(eye, view_projection, aim);
    if (!best) return;
    auto& unit = units_[best->first];
    if (unit.current.empty() || best->second >= unit.cars.size()) return;
    const auto heading_of = [&](const std::size_t i) {
        const auto here = pose(unit, i);
        const glm::vec3 along = here.front - here.rear;
        return std::atan2(along.x, along.z);
    };
    if (car_view_ == CarView::off) {
        person_camera_ = camera;
        follow_ = false;
    } else {
        const std::size_t old = car_view_index(unit);
        car_view_memory_[unit.cars[old].key] = {.yaw_from_heading = camera.yaw - heading_of(old),
                                                .pitch = camera.pitch,
                                                .distance = camera.distance,
                                                .zoom = camera.zoom_target};
    }
    car_view_ = CarView::car;
    car_view_car_ = best->second;
    const auto here = pose(unit, car_view_car_);
    glm::vec3 forward = here.front - here.rear;
    forward.y = 0.0f;
    forward = glm::length(forward) > 0.01f ? glm::normalize(forward) : glm::vec3{0.0f, 0.0f, 1.0f};
    const glm::vec3 side{forward.z, 0.0f, -forward.x};
    const glm::vec3 towards_eye = glm::normalize(forward + side * 0.6f);
    const float length = unit.cars[car_view_car_].definition ? unit.cars[car_view_car_].definition->length : 20.0f;
    camera.yaw = std::atan2(towards_eye.x, towards_eye.z);
    camera.pitch = 0.2f;
    camera.distance = std::clamp(length * 1.2f, 15.0f, 50.0f);
    camera.set_zoom(1.0f);
    if (const auto kept = car_view_memory_.find(unit.cars[car_view_car_].key); kept != car_view_memory_.end()) {
        camera.yaw = heading_of(car_view_car_) + kept->second.yaw_from_heading;
        camera.pitch = kept->second.pitch;
        camera.distance = kept->second.distance;
        camera.set_zoom(kept->second.zoom);
    }
    update_car_view(camera);
    say(trf("view from car %s", std::to_string(car_view_car_ + 1).c_str()));
}

void TrainView::update_car_view(ViewerCamera& camera) {
    const Unit* unit = follow_id_ != 0 ? find_unit(follow_id_) : nullptr;
    if (!unit && !units_.empty()) unit = &units_.front();
    if (!unit || unit->current.empty() || unit->cars.empty()) return;
    const std::size_t i = car_view_index(*unit);
    const auto body = body_pose(*unit, i, true);
    if (!body) return;
    camera.fly = false;
    camera.min_far = 20000.0f;
    // About the middle of the body's height.
    camera.target = glm::vec3{body->transform[3]} + glm::vec3{0.0f, 2.2f, 0.0f};
}

std::vector<TrainView::CouplerJerk> TrainView::take_coupler_jerks() {
    std::vector<CouplerJerk> out;
    out.reserve(coupler_jerks_.size());
    for (auto jerk : coupler_jerks_) {
        if (jerk.unit >= units_.size()) continue;
        const auto& unit = units_[jerk.unit];
        if (!unit.train || jerk.car + 1 >= unit.train->cars().size()) continue;
        const auto a = body_pose(unit, jerk.car, false);
        const auto b = body_pose(unit, jerk.car + 1, false);
        if (!a || !b) continue;
        // Half the car before it on towards the next one's middle.
        const glm::vec3 from{a->transform[3]}, to{b->transform[3]};
        const float apart = glm::length(to - from);
        const auto* definition = unit.train->cars()[jerk.car].definition;
        const float half = definition ? 0.5f * definition->length : 0.5f * apart;
        jerk.at = apart > 1e-3f ? from + (to - from) * ((std::min)(half, apart) / apart) : from;
        out.push_back(jerk);
    }
    coupler_jerks_.clear();
    return out;
}

void TrainView::car_info_key(const bool shift) {
    // As RTS (0x402C88): the first press shows the page (the train as a
    // whole with Shift); then F5 turns the page, Shift+F5 switches to the
    // whole train, and past the last page (or from the whole train) it hides.
    const auto* unit = shown_unit();
    if (!car_info_) {
        car_info_ = true;
        car_info_overall_ = shift;
        car_page_ = 0;
        return;
    }
    if (car_info_overall_ || !unit) {
        car_info_ = false;
        return;
    }
    if (shift) {
        car_info_overall_ = true;
        return;
    }
    car_page_ += car_page_size;
    if (car_page_ >= unit->cars.size()) car_info_ = false;
}

std::vector<bool> TrainView::engine_cars(const std::uint64_t id) const {
    std::vector<bool> out;
    if (const auto* unit = find_unit(id)) {
        out.reserve(unit->cars.size());
        for (const auto& car : unit->cars) out.push_back(car.definition && car.definition->engine.has_value());
    }
    return out;
}

const TrainView::Unit* TrainView::shown_unit() const {
    // The train he is in or was last in first: his driven one, or another's
    // he is aboard (an owner, helper or guest; help() puts it first). The
    // followed one only without such (2026-12-12: after a coupling and a
    // cut the camera still followed the freight part, under the old number,
    // and F5 showed it, not his engine).
    const Unit* unit = nullptr;
    // One he chose on Track control, the camera still on it (the cut-off
    // cars he loads, another's train), first.
    if (follow_chosen_ != 0 && follow_chosen_ == follow_id_) unit = find_unit(follow_chosen_);
    if (!unit && !units_.empty() && units_.front().train
        && (units_.front().role == Role::driven || (helping_ != 0 && units_.front().train->id() == helping_)))
        unit = &units_.front();
    if (!unit && follow_id_ != 0) unit = find_unit(follow_id_);
    // The first one only when it is not another computer's: a network
    // player with no train had the first train the server put down shown
    // as his (2026-12-19: its speed, limit and signal, F5 its cars).
    if (!unit && !units_.empty() && !units_.front().remote) unit = &units_.front();
    return unit && unit->train && unit->train->placed() ? unit : nullptr;
}

namespace {

// "%3 мост", "%A ...": a siding or platform named as a mark for the
// announcer (САВПЭ), not a place (Kuban: %1 %3 %7 %8 %A, 136 of its 690
// siding ends; Chernyshevsk 180 of 1752, some with a Cyrillic letter).
[[nodiscard]] bool service_mark(const std::string_view name) {
    return !name.empty() && name[0] == '%';
}

} // namespace

void TrainView::load_profile_strip_mode() {
    if (profile_strip_on_) return;
    // 0: off, 1: the usual profile, 2: with the crossings and the track-side
    // КТСМ / УКСПС the route has.
    const auto mode = std::atoi(remembered("profile_strip").value_or("0").c_str());
    profile_strip_on_ = mode != 0;
    profile_strip_extended_ = mode == 2;
}

void TrainView::toggle_profile_strip() {
    load_profile_strip_mode();
    if (!*profile_strip_on_) {
        *profile_strip_on_ = true;
        profile_strip_extended_ = false;
    } else if (!profile_strip_extended_) {
        profile_strip_extended_ = true;
    } else {
        *profile_strip_on_ = false;
        profile_strip_extended_ = false;
    }
    remember("profile_strip", !*profile_strip_on_ ? "0" : profile_strip_extended_ ? "2" : "1");
    profile_built_at_ = -1e9;
}

void TrainView::toggle_drive_panel() {
    if (!drive_panel_on_) drive_panel_on_ = remembered("drive_panel").value_or("0") == "1";
    drive_panel_on_ = !*drive_panel_on_;
    remember("drive_panel", *drive_panel_on_ ? "1" : "0");
}

void TrainView::draw_profile_strip(const Unit& unit) {
#ifdef OPENRTS_HAS_IMGUI
    if (!profile_strip_) profile_strip_ = std::make_unique<ProfileStrip>();
    auto& strip = *profile_strip_;
    const auto& train = *unit.train;
    const double now = ImGui::GetTime();
    (void)strip.take_changed(); // a new span or shift: built again below when it goes past the built way
    const double left = strip.left(), right = strip.right();
    const bool outside = left < profile_left_ || right > profile_right_;
    if (now - profile_built_at_ >= 1.0 || outside || profile_train_ != train.id()) {
        profile_built_at_ = now;
        profile_train_ = train.id();
        profile_marks_.clear();
        const auto lead = train.leading_end();
        if (!lead) {
            profile_ = {};
        } else {
            // A little more than shown, each way: the track's joints.
            const double margin = 0.25 * strip.span();
            const double ahead = (std::max)(right + margin, 100.0);
            const double behind = (std::max)(-left + margin, (std::max)(train.length(), 100.0) + 100.0);
            profile_ = simulation::track_profile(*network_, *lead, ahead, behind);
            profile_elements_ = profile_.elements();
            profile_left_ = -profile_.behind;
            profile_right_ = profile_.ahead;
            for (const auto& [km, distance] : limits_->mileposts_along(*lead, ahead, behind)) {
                char text[16];
                std::snprintf(text, sizeof text, "%.0f", km);
                profile_marks_.push_back({ProfileMark::Kind::kilometre, distance, text, 0});
            }
            for (const auto& [speed, distance] : limits_->limits_ahead(train, unit.speed_category(), ahead, 64)) {
                char text[16];
                std::snprintf(text, sizeof text, "%.0f", speed * 3.6f);
                profile_marks_.push_back({ProfileMark::Kind::limit, distance, text, 0});
            }
            if (signals_) {
                // The chain ahead of the end that leads.
                const auto front = train.front_end();
                const bool front_leads = !front || (front->node() == lead->node() && std::abs(front->offset() - lead->offset()) < 1e-3);
                for (const auto& at : signals_->positions(train, front_leads)) {
                    if (!(at.flags & 1u) || at.distance > ahead) continue; // a normal head
                    // The lamp of its normal heads' strongest aspect, in the
                    // map's palette; dark if that head lights nothing (the
                    // map's rule, 2026-12-13).
                    const auto aspect = static_cast<int>(at.aspect[0]);
                    bool dark = false;
                    if (at.object < signals_->objects().size()) {
                        const auto& heads = signals_->heads();
                        const simulation::SignalHead* strongest = nullptr;
                        for (const auto h : signals_->objects()[at.object].heads) {
                            const auto& head = heads[h];
                            if (!head.type || head.type->function != formats::SignalFunction::normal || static_cast<int>(head.state) != aspect) continue;
                            if (!strongest || simulation::head_dark(*strongest)) strongest = &head;
                        }
                        dark = strongest && simulation::head_dark(*strongest);
                    }
                    const std::uint32_t colour = trackmap::signal_aspect_colour(aspect, dark);
                    profile_marks_.push_back({ProfileMark::Kind::signal, at.distance, signal_names_ ? signal_names_(at.object) : std::string(), colour});
                }
            }
            for (const auto& place : stations_ahead(unit)) {
                if (place.distance > ahead) continue;
                profile_marks_.push_back({place.siding ? ProfileMark::Kind::siding : ProfileMark::Kind::station, place.distance, place.name, 0});
            }
            if (profile_strip_extended_ && lead) {
                // The second Ctrl+F4: what the route puts beside the track.
                // Crossings are real track items; КТСМ and УКСПС are named
                // objects on the routes that have them, so a route without
                // them simply shows no such marks.
                const auto named = [](const formats::TrackItem& item) {
                    if (item.kind == formats::TrackItemKind::level_crossing) return true;
                    if (item.kind != formats::TrackItemKind::other && item.kind != formats::TrackItemKind::hazard) return false;
                    const std::string text = item.name + " " + item.keyword;
                    return text.find("КТСМ") != std::string::npos || text.find("УКСПС") != std::string::npos ||
                           text.find("KTSM") != std::string::npos || text.find("UKSPS") != std::string::npos;
                };
                const auto found = simulation::look_ahead(*network_, lead->node(), lead->offset(), lead->forward(), ahead,
                                                          named, 120);
                for (const auto& item : found.items) {
                    if (item.item >= network_->database().items.size()) continue;
                    const auto& object = network_->database().items[item.item];
                    if (object.kind == formats::TrackItemKind::level_crossing) {
                        profile_marks_.push_back({ProfileMark::Kind::crossing, item.distance, "переезд", 0});
                        continue;
                    }
                    const std::string text = object.name + " " + object.keyword;
                    const bool uksps = text.find("УКСПС") != std::string::npos || text.find("UKSPS") != std::string::npos;
                    profile_marks_.push_back({uksps ? ProfileMark::Kind::uksps : ProfileMark::Kind::ktsm, item.distance,
                                              object.name.empty() ? (uksps ? "УКСПС" : "КТСМ") : object.name, 0});
                }
            }
        }
    }
    ProfileView view;
    view.profile = &profile_;
    view.elements = profile_elements_;
    view.marks = profile_marks_;
    view.train_length = train.length();
    view.mass_tonnes = train.mass() / 1000.0;
    view.cars = unit.cars.size();
    view.extended = profile_strip_extended_;
    strip.draw(view);
#else
    (void)unit;
#endif
}

std::vector<TrainView::PlaceAhead> TrainView::stations_ahead(const Unit& unit) const {
    std::vector<PlaceAhead> result;
    const auto& items = network_->database().items;
    std::set<std::string> seen;
    const auto add = [&](const std::uint32_t item, const double distance) {
        if (item >= items.size()) return;
        if (items[item].kind == formats::TrackItemKind::siding) {
            // A siding's two ends carry its name: the nearer one.
            const auto& name = items[item].name;
            if (name.empty() || (!service_marks_ && service_mark(name)) || !seen.insert("\x01" + name).second) return;
            result.push_back({name, distance, true});
            return;
        }
        if (items[item].kind != formats::TrackItemKind::platform) return;
        const auto& platform = items[item];
        // "station, platform"; a platform named after its station adds only
        // the rest ("о.п. Фабрика кожизделий п.I" -> "о.п. Фабрика кожизделий, п.I").
        std::string label = platform.station.empty() ? platform.name : platform.station;
        if (!platform.station.empty() && !platform.name.empty() && platform.name != platform.station) {
            std::string_view rest = platform.name;
            if (rest.starts_with(platform.station)) rest.remove_prefix(platform.station.size());
            while (!rest.empty() && (rest.front() == ' ' || rest.front() == ',' || rest.front() == '-')) rest.remove_prefix(1);
            if (!rest.empty()) label += ", " + std::string(rest);
        }
        if (label.empty() || (!service_marks_ && service_mark(label)) || !seen.insert(label).second) return;
        result.push_back({label, distance, false});
    };
    // Along the path when the train has one, else along the junctions as set.
    const auto id = unit.train->id();
    const auto* route = dispatcher_->route(id);
    const auto* progress = dispatcher_->progress(id);
    if (route && progress && progress->on_route) {
        for (std::size_t l = progress->leg; l < route->legs.size() && result.size() < 16; ++l) {
            const auto& leg = route->legs[l];
            const double base = l == progress->leg ? progress->head : 0.0;
            for (const auto& span : leg.spans) {
                if (span.start + span.length() < base) continue;
                const auto* node = network_->node(span.node);
                if (!node) continue;
                std::vector<std::pair<double, std::uint32_t>> here;
                for (const auto& entry : node->items) {
                    const double low = (std::min)(span.from, span.to), high = (std::max)(span.from, span.to);
                    if (entry.offset < low || entry.offset > high) continue;
                    const double along = span.start + (span.forward ? entry.offset - span.from : span.from - entry.offset) - base;
                    if (along >= 0.0) here.emplace_back(along, entry.item);
                }
                std::sort(here.begin(), here.end());
                for (const auto& [along, item] : here) add(item, along);
            }
            if (l != progress->leg) break; // the next leg runs back: only the current one
        }
        return result;
    }
    const auto lead = unit.train->leading_end();
    if (!lead) return result;
    const auto ahead = simulation::look_ahead(*network_, lead->node(), lead->offset(), lead->forward(), 40000.0,
                                              [](const formats::TrackItem& item) {
                                                  return item.kind == formats::TrackItemKind::platform || item.kind == formats::TrackItemKind::siding;
                                              },
                                              80);
    for (const auto& found : ahead.items) add(found.item, found.distance);
    return result;
}

bool TrainView::begin_panel(const char* id, HudPanel& place, const float default_x, const float default_y,
                            const float bg_alpha, const float fixed_width, const float fixed_height) {
#ifdef OPENRTS_HAS_IMGUI
    // The game's picture: the window, or the map editor's panel.
    const auto view = ui::game_view();
    const auto display = view.size;
    if (!place.loaded) {
        place.loaded = true;
        place.x = default_x;
        place.y = default_y;
        if (const auto saved = remembered(place.key)) {
            // "x y", fractions of the display.
            char* end = nullptr;
            const float x = std::strtof(saved->c_str(), &end);
            const char* rest = end;
            const float y = std::strtof(rest, &end);
            if (end != rest) {
                place.x = std::clamp(x, 0.0f, 1.0f);
                place.y = std::clamp(y, 0.0f, 1.0f);
            }
        }
    }
    // Moved by hand (NoMove): dragging anywhere on the panel shifts its
    // anchor, so a right-anchored panel keeps its right edge while its text
    // gets wider or narrower. A fixed panel takes its size from the caller.
    const bool fixed_size = fixed_width > 0.0f && fixed_height > 0.0f;
    const bool fixed_width_only = fixed_width > 0.0f && fixed_height <= 0.0f;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
        | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground;
    flags |= fixed_size ? ImGuiWindowFlags_NoResize : ImGuiWindowFlags_AlwaysAutoResize;
    // The drive panel's plate replaces the stock window background; its
    // opacity is the old bg_alpha, and 0 leaves the plate to the panel.
    place.plate = bg_alpha > 0.0f;
    place.plate_alpha = std::clamp(bg_alpha, 0.0f, 1.0f);
    if (place.plate) hud::push_window_style();
    // Kept below the profile strip while it is shown.
    ImGui::SetNextWindowPos(ImVec2(place.x * display.x, (std::max)(place.y * display.y, hud_top_)), ImGuiCond_Always, ImVec2(place.pivot_x, 0.0f));
    if (fixed_size) ImGui::SetNextWindowSize(ImVec2{fixed_width, fixed_height}, ImGuiCond_Always);
    else if (fixed_width_only) ImGui::SetNextWindowSizeConstraints(ImVec2{fixed_width, 0.0f}, ImVec2{fixed_width, FLT_MAX});
    ImGui::SetNextWindowBgAlpha(0.0f);
    const bool open = ImGui::Begin(id, nullptr, flags);
    place.font = open;
    if (open) {
        hud::push_window_font();
        if (place.plate) {
            hud::plate(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), ImGui::GetWindowSize(), hud::plate_radius,
                       place.plate_alpha);
        }
        if (display.x > 0.0f && display.y > 0.0f) {
            // A panel wider than the screen or a remembered place from a
            // narrower font: keep the whole panel on the screen, as a drag does.
            const auto size = ImGui::GetWindowSize();
            const float low_x = place.pivot_x * size.x / display.x;
            const float high_x = 1.0f - (1.0f - place.pivot_x) * size.x / display.x;
            place.x = std::clamp(place.x, (std::min)(low_x, high_x), (std::max)(low_x, high_x));
            place.y = std::clamp(place.y, 0.0f, (std::max)(1.0f - size.y / display.y, 0.0f));
            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) place.dragging = true;
            if (place.dragging) {
                const auto delta = ImGui::GetIO().MouseDelta;
                place.x = std::clamp(place.x + delta.x / display.x, (std::min)(low_x, high_x), (std::max)(low_x, high_x));
                place.y = std::clamp(place.y + delta.y / display.y, 0.0f, (std::max)(1.0f - size.y / display.y, 0.0f));
            }
        }
    }
    return open;
#else
    (void)id;
    (void)place;
    (void)default_x;
    (void)default_y;
    (void)bg_alpha;
    (void)fixed_width;
    (void)fixed_height;
    return false;
#endif
}

bool TrainView::begin_cars_window(const float default_x, const float default_y) {
#ifdef OPENRTS_HAS_IMGUI
    const auto view = ui::game_view();
    ImGui::SetNextWindowPos(view.offset(default_x * view.size.x, (std::max)(default_y * view.size.y, hud_top_)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.75f);
    cars_window_kept_ = true;
    // Wider than the window: it scrolls sideways.
    return ImGui::Begin((std::string(tr("The train's cars")) + " (F5)###car_info").c_str(), &cars_window_kept_,
                        ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
#else
    (void)default_x;
    (void)default_y;
    return false;
#endif
}

void TrainView::end_cars_window() {
#ifdef OPENRTS_HAS_IMGUI
    ImGui::End();
    if (!cars_window_kept_) car_info_ = false;
#endif
}

void TrainView::end_panel(HudPanel& place) {
#ifdef OPENRTS_HAS_IMGUI
    if (place.font) hud::pop_window_font();
    ImGui::End();
    if (place.plate) hud::pop_window_style();
    place.font = false;
    place.plate = false;
    if (place.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        place.dragging = false;
        char text[64];
        std::snprintf(text, sizeof text, "%.4f %.4f", place.x, place.y);
        remember(place.key, text);
    }
#else
    (void)place;
#endif
}

void TrainView::open_air_inspector(const std::size_t car) {
    if (units_.empty() || car >= units_.front().cars.size()) return;
    air_inspector_.open(units_.front().cars[car].key);
}

void TrainView::draw_air_inspector() {
    if (!air_inspector_.is_open()) return;
    const auto where = find_car(air_inspector_.car_key());
    if (!where) {
        air_inspector_.draw(nullptr, 0, {}, false);
        return;
    }
    const auto& unit = units_[where->first];
    air_inspector_.draw(unit.train.get(), where->second, car_label(unit.cars[where->second]), unit.remote,
                        car_overrides_ && unit.train ? car_overrides_(*unit.train, where->second) : std::vector<simulation::CarDataStore::Row>{});
}

void TrainView::draw_hud() {
    draw_car_menu();
    draw_air_inspector();
#ifdef OPENRTS_HAS_IMGUI
    if (cargo_time_ > 0.0f && !cargo_text_.empty()) {
        // The car menu's "Cargo information" (RTS shows it as a message for 30 s).
        const auto size = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2{size.x * 0.5f, size.y * 0.25f}, ImGuiCond_Always, ImVec2{0.5f, 0.0f});
        hud::push_window_style();
        ImGui::SetNextWindowBgAlpha(0.0f);
        if (ImGui::Begin("###cargo_info", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
                             | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground)) {
            hud::push_window_font();
            hud::plate(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), ImGui::GetWindowSize());
            hud::heading(tr("Cargo information"), 22.0f);
            ImGui::Separator();
            ImGui::TextUnformatted(cargo_text_.c_str());
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
    }
    const auto* unit = shown_unit();
    if (!unit) return;
    const auto& train = *unit->train;
    const auto display = ui::game_view().size;
    load_profile_strip_mode();
    hud_top_ = *profile_strip_on_ ? ProfileStrip::height() + 4.0f : 0.0f;
    // Default places: 10 px from the side, 60 px from the top.
    const float margin_x = display.x > 0.0f ? 10.0f / display.x : 0.0f;
    const float margin_y = display.y > 0.0f ? 60.0f / display.y : 0.0f;
    const auto limit = limit_of(*unit);
    const auto ordinate = limits_->ordinate(train);
    if (capture_car_info() && !car_info_shown_once_) {
        car_info_ = true;
        car_info_overall_ = false;
        car_info_shown_once_ = true;
    }
    if (car_info_) {
        // Fixed width: the columns must not resize the panel page by page.
        // The one exception is the chocks column: it is there only when a
        // car has them, and only then the panel is 80 px wider.
        const bool any_chocks = std::any_of(train.cars().begin(), train.cars().end(),
                                            [](const simulation::CarState& state) { return state.chocks != 0; });
        const float f5_width = (std::max)(1.0f, (std::min)(display.x - 20.0f, any_chocks ? 1120.0f : 1040.0f));
        if (begin_panel("##car_info", car_info_place_, margin_x, margin_y, 1.0f, f5_width)) {
            hud::heading(tr("Train"));
            ImGui::Separator();
            if (car_info_overall_) {
                std::size_t passenger = 0, freight = 0, engines = 0;
                for (const auto& car : unit->cars) {
                    if (!car.definition) continue;
                    if (car.definition->engine) ++engines;
                    else if (car.definition->kind == formats::WagonKind::passenger) ++passenger;
                    else ++freight;
                }
                ImGui::Text(tr("Overall: mass %.1f t, length %.0f m, units %zu (passenger %zu, freight %zu, engines %zu)"),
                            train.mass() / 1000.0, train.length(), unit->cars.size(), passenger, freight, engines);
                // The driven car's pressures, so a small window shows them
                // without the car pages (testers, 2026-11-12).
                if (unit->remote && unit->shown) {
                    // A helper's: the engineer's car and its УР as he sent them (0x45E5).
                    const auto i = unit->shown->driven;
                    if (i < train.cars().size()) {
                        const auto& state = train.cars()[i];
                        const float ur = unit->shown->equalising;
                        ImGui::Text(tr("Driven car %zu: pipe %.2f  equalising %s  cylinder %.2f atm"), i + 1, state.pipe,
                                    ur >= 0.0f ? trf("%.2f", ur).c_str() : "-", state.cylinder);
                    }
                } else if (unit == &units_.front()) {
                    const auto i = driven_car();
                    if (i < train.cars().size()) {
                        const auto& state = train.cars()[i];
                        const auto ur = equalising_of(0, i);
                        ImGui::Text(tr("Driven car %zu: pipe %.2f  equalising %s  cylinder %.2f atm"), i + 1, state.pipe,
                                    ur ? trf("%.2f", *ur).c_str() : "-", state.cylinder);
                    }
                }
                ImGui::Text(tr("Brake pressing %.0f tf per 100 tf of weight (as cast-iron shoes), brakes' condition %s"),
                            train.brake_pressing(), train.brake_condition() == 0 ? tr("none (as the files)") : std::to_string(train.brake_condition()).c_str());
                std::size_t chocked = 0;
                for (const auto& state : train.cars())
                    if (state.chocks != 0) ++chocked;
                if (chocked > 0) ImGui::Text(tr("Chocks under %zu cars"), chocked);
            } else {
                char next[64];
                std::snprintf(next, sizeof next, "%s", tr("none"));
                if (limit.ahead > 0.0f) std::snprintf(next, sizeof next, tr("%.0f km/h in %.0f m"), limit.ahead * 3.6f, limit.ahead_distance);
                ImGui::Text(tr("Overall: speed %.2f km/h, acceleration %.3f m/s2, limit %.0f km/h, next limit %s, km %s"),
                            train.speed() * 3.6, train.cars().front().acceleration, limit.current * 3.6f, next,
                            ordinate ? (std::to_string(static_cast<int>(*ordinate)) + "." + std::to_string(static_cast<int>(std::abs(*ordinate) * 100.0) % 100)).c_str() : "-");
                const auto& states = train.cars();
                const auto last = (std::min)(car_page_ + car_page_size, unit->cars.size());
                // A car a row (RTS's F5 takes two lines a car, which filled
                // the screen). The speed and acceleration are the train's,
                // above. The УР: only the driven car's valve keeps one.
                // Another's train (a helper's): his car, its УР and the
                // couplers as his simulation has them (0x45E5).
                const auto* shown = unit->remote && unit->shown ? &*unit->shown : nullptr;
                const auto driven = shown ? shown->driven : unit == &units_.front() ? driven_car() : SIZE_MAX;
                // The coupler: the force the joint passes (Train::joint_forces:
                // on the move by Newton, RTS's CF stopping at the springs' full
                // stretch, 100 kN on a flat car, 20 on a gondola).
                auto joint_force = train.joint_forces();
                if (shown)
                    for (std::size_t k = 0; k < joint_force.size() && k < shown->cars.size(); ++k) joint_force[k] = shown->cars[k].joint;
                // The РК: a 483's control chamber under the realistic air,
                // the level it releases at in the flat mode (docs/train.md).
                // A right click on a car's name opens the pick below, outside
                // the table: a table pushes its own ID, so a popup opened in
                // a cell would not be the one begun after it.
                bool pick_car = false;
                // The strongest coupler forces: shown below the fixed table.
                float pull = 0.0f, squeeze = 0.0f;
                std::size_t pull_at = 0, squeeze_at = 0;
                const int columns = any_chocks ? 12 : 11;
                if (ImGui::BeginTable("##car_pages", columns, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
                    constexpr const char* titles[] = {"No.", "Car", "t", "Pipe", "Equalising", "Aux", "Control ch.", "Cyl.",
                                                      "Force, kN", "Brake, kN", "Coupler, kN", "Chocks"};
                    constexpr float weights[] = {0.45f, 1.75f, 0.55f, 0.6f, 0.8f, 0.55f, 0.8f, 0.6f, 0.75f, 0.75f, 1.4f, 0.55f};
                    for (int column = 0; column < columns; ++column)
                        ImGui::TableSetupColumn(tr(titles[column]), ImGuiTableColumnFlags_WidthStretch, weights[column]);
                    ImGui::TableHeadersRow();
                    for (std::size_t i = car_page_; i < last && i < states.size(); ++i) {
                        const auto& car = unit->cars[i];
                        const auto& state = states[i];
                        // Marks: the handbrake, the chocks (by the car's own
                        // ends, as the car menu puts them), a derailment.
                        std::string marks;
                        if (tape_.recording() && car.key == tape_car_key_) marks += tr(" [TAPE]");
                        if (state.handbrake > 0.0f) marks += trf(" [HANDBRAKE %d%%]", static_cast<int>(state.handbrake * 100.0f));
                        if (state.chocks != 0) {
                            const bool front = (state.chocks & simulation::chock_front) != 0, rear = (state.chocks & simulation::chock_rear) != 0;
                            marks += front && rear ? tr(" [CHOCKS front and rear]") : front ? tr(" [CHOCK front]") : tr(" [CHOCK rear]");
                        }
                        if (state.derailed) marks += tr(" [DERAILED]");
                        // Its load (pickups' bulk, liquids, objects): the kind and how full.
                        if (car.cargo && !car.cargo->empty()) {
                            std::string what;
                            for (const auto& load : car.cargo->loads()) {
                                if (!load.object.empty()) {
                                    const auto* object = cargo_catalog_ ? cargo_catalog_->object(load.object) : nullptr;
                                    what = object ? object->name : load.object;
                                } else if (const auto* kind = cargo_catalog_ ? cargo_catalog_->kinds.find(load.cargo) : nullptr) {
                                    what = cargo_catalog_->name(*kind);
                                }
                                if (!what.empty()) break;
                            }
                            marks += trf(" [cargo %s %.0f%%]", what.empty() ? tr("cargo") : what.c_str(), car.cargo->fill_percent());
                        }
                        // Wheel slide and the shoes (the realistic air, adhesion.hpp).
                        if (state.wheelslip != 0) {
                            std::string slipping;
                            for (std::uint32_t a = 0; a < 32; ++a)
                                if (state.wheelslip & (1u << a)) slipping += (slipping.empty() ? "" : ",") + std::to_string(a + 1);
                            marks += state.wheelslip == 15 && state.axles == 0 ? tr(" [WHEEL SLIP]") : trf(" [WHEEL SLIP: axles %s]", slipping.c_str());
                        }
                        // openRTS's limit: each axle's force as a share of its grip (the first of a bogie the most).
                        if (state.axles > 0 && std::abs(state.force) > 1.0f) {
                            std::string shares;
                            for (std::size_t a = 0; a < state.axles; ++a)
                                shares += (a == 0 ? "" : " ") + std::to_string(static_cast<int>(std::lround(std::abs(state.slip_ratio[a]) * 100.0f)))
                                          + ((state.wheelslip & (1u << a)) ? "*" : "");
                            marks += trf(" [grip by axle %s %%]", shares.c_str());
                        }
                        if (const float flat = (std::max)(state.flat[0], state.flat[1]); flat >= 0.1f) marks += trf(" [wheel flat %.1f mm]", flat);
                        if (state.sliding()) marks += tr(" [WHEEL SLIDE]");
                        else if (state.slid >= 0.5f) marks += trf(" [slid %.0f m]", state.slid);
                        if ((std::max)(state.shoe_state[0].wet, state.shoe_state[1].wet) >= 0.5f) marks += tr(" [shoes wet]");
                        // Wooden shoes: alight, smouldering, burnt away.
                        if (state.shoe_state[0].burning || state.shoe_state[1].burning) {
                            marks += tr(" [SHOES ON FIRE]");
                        } else if ((train.brake_shoe(i, 0) == formats::BrakeShoe::wood && state.shoe_state[0].heat >= simulation::wood_smoulders) ||
                                   (train.brake_shoe(i, 1) == formats::BrakeShoe::wood && state.shoe_state[1].heat >= simulation::wood_smoulders)) {
                            marks += tr(" [shoes smouldering]");
                        }
                        if (state.shoe_state[0].wear >= 1.0f || state.shoe_state[1].wear >= 1.0f) marks += tr(" [shoes burnt away]");
                        if ((std::max)(state.shoe_state[0].heat, state.shoe_state[1].heat) >= 100.0f) {
                            marks += trf(" [shoes +%.0f K]", (std::max)(state.shoe_state[0].heat, state.shoe_state[1].heat));
                        }
                        // Valves a hand opened (the car menu): they bleed the cylinder
                        // or vent the pipe, so they are said here.
                        if (state.valves & simulation::valve_release) marks += tr(" [RELEASE VALVE OPEN]");
                        if (state.valves & simulation::valve_emergency) marks += tr(" [EMERGENCY VALVE OPEN]");
                        // A DLL's own brake force (Engine::BrakeForce: the
                        // dynamic brake, or an EP brake it works by itself):
                        // the brake column has it, the cylinder does not.
                        const auto u = static_cast<std::size_t>(unit - units_.data());
                        if (const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr;
                            out && out->has_engine && std::abs(out->engine.brake_force) >= 500.0f) {
                            marks += trf(" [DLL brake %.0f kN]", out->engine.brake_force / 1000.0f);
                        }
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::Text("%02zu", i + 1);
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(car.definition ? car.definition->name.c_str() : "?");
                        // A right click on the car: its bogie or coupling menu.
                        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                            f5_car_pick_ = std::pair{unit->train->id(), i};
                            pick_car = true;
                        }
                        ImGui::TableNextColumn();
                        ImGui::Text("%.1f", car.definition ? car.definition->mass / 1000.0f : 0.0f);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", state.pipe);
                        ImGui::TableNextColumn();
                        if (const auto ur = i != driven                     ? std::nullopt
                                            : shown ? (shown->equalising >= 0.0f ? std::optional<float>(shown->equalising) : std::nullopt)
                                                    : equalising_of(0, i)) {
                            ImGui::Text("%.2f", *ur);
                        } else {
                            ImGui::TextDisabled("-");
                        }
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", state.auxiliary);
                        ImGui::TableNextColumn();
                        if (car.definition && (car.definition->brakes.system & 5) &&
                            simulation::distributor_kind(*car.definition) == simulation::DistributorKind::vr483) {
                            ImGui::Text("%.2f", state.control);
                        } else {
                            ImGui::TextDisabled("-");
                        }
                        // The cylinder the brake force takes: the train brake's
                        // or the independent brake's, the higher (RTS's
                        // BrakeForce; an EMU's DLL may brake its own car with
                        // the independent one), marked when it is that one.
                        ImGui::TableNextColumn();
                        if (state.independent > state.cylinder + 0.005f) {
                            ImGui::Text("%.2f %s", state.independent, tr("(ind.)"));
                        } else {
                            ImGui::Text("%.2f", state.cylinder);
                        }
                        ImGui::TableNextColumn();
                        ImGui::Text("%.1f", state.force / 1000.0f);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.1f", state.brake_force / 1000.0f);
                        ImGui::TableNextColumn();
                        if (i + 1 < states.size()) {
                            ImGui::Text("%.0f", joint_force[i] / 1000.0f);
                        } else {
                            ImGui::TextDisabled("-");
                        }
                        if (any_chocks) {
                            ImGui::TableNextColumn();
                            if (state.chocks != 0) ImGui::TextUnformatted("+");
                        }
                    }
                    // The whole train (every page): the traction and brake
                    // forces summed; the couplers' forces are inner and cancel
                    // in a sum, so the strongest pull and squeeze, the joint's
                    // number counted from the front (as RTS numbers them).
                    double mass = 0.0, force = 0.0, brake = 0.0;
                    for (std::size_t k = 0; k < states.size(); ++k) {
                        mass += k < unit->cars.size() && unit->cars[k].definition ? unit->cars[k].definition->mass : 0.0f;
                        force += states[k].force;
                        brake += states[k].brake_force;
                        if (k + 1 < states.size()) {
                            const float c = joint_force[k];
                            if (c > pull) pull = c, pull_at = k + 1;
                            if (-c > squeeze) squeeze = -c, squeeze_at = k + 1;
                        }
                    }
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted("="); // the font has no Greek: no Σ
                    ImGui::TableNextColumn();
                    ImGui::Text(tr("whole train, %zu cars"), states.size());
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", mass / 1000.0);
                    for (int k = 0; k < 5; ++k) ImGui::TableNextColumn();
                    ImGui::TableNextColumn();
                    ImGui::Text("%.1f", force / 1000.0);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.1f", brake / 1000.0);
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("-");
                    ImGui::EndTable();
                }
                // The strongest pull and squeeze, kept out of the fixed
                // Coupler cell: the line is longer than the column.
                if (pull_at || squeeze_at) {
                    ImGui::Text(tr("most pulled %.0f (No. %zu), squeezed %.0f (No. %zu)"), pull / 1000.0f, pull_at, squeeze / 1000.0f, squeeze_at);
                }
                // F5's right click: which of the car's bogies or couplings.
                if (pick_car) ImGui::OpenPopup("##f5_car_pick");
                if (ImGui::BeginPopup("##f5_car_pick")) {
                    if (f5_car_pick_) {
                        const auto [train_id, index] = *f5_car_pick_;
                        ImGui::TextDisabled("%s", trf("car %zu", index + 1).c_str());
                        const auto open = [&](const bool coupling, const bool front) {
                            car_menu_ = CarMenu{.coupling = coupling, .train = train_id, .car = index, .front = front, .remote = true};
                            last_car_menu_ = car_menu_;
                            car_menu_choice_.reset();
                            ImGui::CloseCurrentPopup();
                        };
                        if (ImGui::Selectable(tr("Bogie towards the train's head"))) open(false, true);
                        if (ImGui::Selectable(tr("Bogie towards the train's tail"))) open(false, false);
                        if (ImGui::Selectable(tr("Coupling towards the head"))) open(true, true);
                        if (ImGui::Selectable(tr("Coupling towards the tail"))) open(true, false);
                        // The car's air of parts as it runs (docs/pneumatics.md, "The inspector").
                        ImGui::Separator();
                        if (ImGui::Selectable(tr("Pneumatics inspector (the air of parts)"))) {
                            if (const auto* picked = find_unit(train_id); picked && index < picked->cars.size())
                                air_inspector_.open(picked->cars[index].key);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    ImGui::EndPopup();
                }
                // What else acts on the whole train: the grade (+ pulls it
                // towards its rear) and the rolling resistance.
                double grade = 0.0, resistance = 0.0;
                for (const auto& s : states) {
                    grade += s.grade;
                    resistance += s.resistance;
                }
                ImGui::Text(tr("Whole train: grade %.1f kN (+ pulls to the rear), resistance %.1f kN"), grade / 1000.0, resistance / 1000.0);
                ImGui::TextDisabled(tr("F5: next page (%zu-%zu of %zu)  Shift+F5: the whole train"), car_page_ + 1, last, unit->cars.size());
            }
        }
        end_panel(car_info_place_);
    }
    if (limits_panel_) {
        if (begin_panel("##limits", limits_place_, 1.0f - margin_x, margin_y)) {
            hud::heading(tr("Speed limits"));
            ImGui::Separator();
            if (limit.current > 0.0f) {
                ImGui::Text(tr("Limit %.0f km/h"), limit.current * 3.6f);
            } else {
                ImGui::TextDisabled("%s", tr("Limit -"));
            }
            if (ordinate) {
                const double km = std::floor(*ordinate);
                const int picket = static_cast<int>((*ordinate - km) * 10.0) + 1;
                ImGui::Text(tr("km %.0f  pk %d  (%.3f)"), km, picket, *ordinate);
            } else {
                ImGui::TextDisabled(tr("km -"));
            }
            ImGui::Separator();
            const auto ahead = limits_->limits_ahead(train, unit->speed_category(), 50000.0, 24);
            if (ImGui::BeginTable("##limits_ahead", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn(tr("Limit, km/h"));
                ImGui::TableSetupColumn(tr("Distance, km"));
                ImGui::TableHeadersRow();
                bool nearest = true;
                for (const auto& [speed, distance] : ahead) {
                    ImGui::TableNextRow();
                    if (nearest) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(255, 255, 255, 24));
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", speed * 3.6f);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f", distance / 1000.0);
                    nearest = false;
                }
                ImGui::EndTable();
            }
            if (ahead.empty()) {
                ImGui::TextDisabled("%s", limit.current > 0.0f ? tr("No limits in the next 50 km") : tr("No limit data for the route"));
            }
            if (signals_) {
                const auto next = signals_->ahead(train);
                if (next.valid) {
                    ImGui::Separator();
                    // Its lights as drawn, then the aspect (2026-12-21).
                    const auto looks = signal_looks(signals_, next);
                    // The panel sizes itself to its lines.
                    ImGui::TextUnformatted(trf("Signal %s (%s) in %.0f m%s", looks.name.c_str(), formats::to_string(next.aspect), next.distance,
                                               next.speed > 0.0f ? (", " + std::to_string(static_cast<int>(next.speed * 3.6f)) + " km/h").c_str() : "")
                                               .c_str());
                }
                if (alsn_) ImGui::Text(tr("ALSN %s"), simulation::alsn_name(alsn_->code(train)));
            }
            ImGui::Separator();
            ImGui::TextDisabled("%s", tr("Ctrl+F5: speed limits and the kilometre"));
        }
        end_panel(limits_place_);
    }
    load_profile_strip_mode();
    if (*profile_strip_on_) draw_profile_strip(*unit);
    if (!drive_panel_on_) drive_panel_on_ = remembered("drive_panel").value_or("0") == "1";
    if (*drive_panel_on_) {
        // F4: the driver's summary (TME's DrivingHudWindow), the design's
        // 382x511 panel. Always the driven train: following another one
        // moves the camera, not whose cab this is.
        const auto& drive_unit = units_.front();
        const auto& drive_train = *drive_unit.train;
        const auto& states = drive_train.cars();
        DrivePanelData data;
        const double kmh = std::abs(drive_train.speed()) * 3.6;
        data.moving = std::abs(drive_train.speed()) >= 0.1f;
        data.speed_kmh = kmh;
        const auto drive_limit = limit_of(drive_unit);
        data.limit_kmh = drive_limit.current > 0.0f ? drive_limit.current * 3.6 : 0.0;
        data.overspeed = drive_limit.current > 0.0f && kmh > data.limit_kmh + 0.5;
        const double acceleration = states.empty() ? 0.0 : states.front().acceleration;
        data.acceleration = std::abs(acceleration) < 0.005 ? 0.0 : (drive_train.speed() >= 0.0f ? acceleration : -acceleration);
        data.tape_recording = tape_rolling();
        const auto cassette_state = cassette_recorder_.state();
        data.cassette_inserted = cassette_inserted_;
        data.cassette_recording = cassette_recording();
        data.cassette_error = cassette_state == simulation::CassetteRecorderState::error ||
                              !cassette_last_error_.empty();
        if (cassette_state == simulation::CassetteRecorderState::error) {
            data.cassette_state = tr("ERROR");
        } else if (cassette_state == simulation::CassetteRecorderState::initializing) {
            data.cassette_state = tr("INIT");
        } else if (data.cassette_recording) {
            data.cassette_state = tr("RECORDING");
        } else if (cassette_state == simulation::CassetteRecorderState::completed) {
            data.cassette_state = tr("STOPPED");
        } else if (cassette_inserted_) {
            data.cassette_state = cassette_last_error_.empty() ? tr("INSERTED") : cassette_last_error_;
        } else if (!cassette_last_error_.empty()) {
            data.cassette_state = cassette_last_error_;
        } else {
            data.cassette_state = tr("NO CASSETTE");
        }
        const auto driven = driven_car();
        const auto* car = driven < states.size() ? &states[driven] : (states.empty() ? nullptr : &states.front());
        // The locomotive's vigilance check: openRTS's KLUB's sign, else the
        // speed recorder's SL_PSS lamp (Brakes.dll's or openRTS's). Both
        // blink, so the triangle follows the lamp's state rather than a
        // timer of the panel's own.
        if (legacy_) {
            if (const auto* klub = legacy_->klub_state(driven);
                klub && (klub->flags & simulation::klub_flag::vigilance)) {
                data.vigilance = true;
                data.vigilance_lit = !(klub->blink > 1.5f || (klub->blink > 0.5f && klub->blink < 1.0f));
            }
        }
        if (!data.vigilance && driven < drive_unit.cars.size() && drive_unit.cars[driven].definition &&
            drive_unit.cars[driven].definition->engine) {
            const auto& recorder = recorder_parameters_of(*drive_unit.cars[driven].definition->engine);
            const auto pss = recorder.settings.cabs.empty() ? -1 : recorder.settings.cabs.front().pss;
            if (pss >= 0) {
                if (const auto* out = cab_state(driven);
                    out && static_cast<std::size_t>(pss) < out->displays.size()) {
                    data.vigilance = true;
                    data.vigilance_lit = out->displays[static_cast<std::size_t>(pss)].state != 0;
                }
            }
            // The cab's locomotive signal (the КЛУБ's, the АЛС-МУ's: Cabin::
            // Signal.Aspect[0], 0 К, 1 КЖ, 2 Б, 3 .. 5 Ж, 6 .. 7 З), out
            // while the ALSN is off.
            const auto driven = driven_car();
            if (const auto* out = legacy_ && driven < unit->cars.size() ? legacy_->output(driven) : nullptr; out && out->has_engine) {
                const auto a = out->cab_aspect;
                const bool lit = out->engine.alsn_on != 0 && a < 8;
                const std::uint32_t colour = !lit ? IM_COL32(90, 90, 90, 255)
                                             : a == 0 ? IM_COL32(230, 50, 40, 255)
                                             : a == 1 ? IM_COL32(240, 130, 40, 255)
                                             : a == 2 ? IM_COL32(240, 240, 240, 255)
                                             : a <= 5 ? IM_COL32(250, 210, 40, 255)
                                                      : IM_COL32(60, 210, 90, 255);
                const char* name = !lit ? tr("out") : a == 0 ? "К" : a == 1 ? "КЖ" : a == 2 ? "Б" : a <= 5 ? "Ж" : "З";
                const auto at = ImGui::GetCursorScreenPos();
                const float h = ImGui::GetTextLineHeight();
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.38f, colour);
                ImGui::Dummy(ImVec2(h, h));
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::Text(tr("Cab signal: %s"), name);
            }
            // The brakes at the driven car: ТЦ, ТМ, УР, ЗР.
            if (const auto& states = train.cars(); driven < states.size()) {
                const auto& c = states[driven];
                const auto ur = equalising_of(0, driven);
                // The cylinder as F5 shows it: the independent brake's when higher.
                const float cylinder = (std::max)(c.cylinder, c.independent);
                char line[96];
                if (ur) std::snprintf(line, sizeof line, tr("ТЦ %.1f  ТМ %.2f  УР %.2f  ЗР %.2f"), cylinder, c.pipe, *ur, c.auxiliary);
                else std::snprintf(line, sizeof line, tr("ТЦ %.1f  ТМ %.2f  ЗР %.2f"), cylinder, c.pipe, c.auxiliary);
                ImGui::TextUnformatted(line);
            }
        }
        const float unknown = std::numeric_limits<float>::quiet_NaN();
        data.pressures[0] = car ? (std::max)(0.0f, car->pipe) : unknown;
        if (const auto ur = car && driven != SIZE_MAX ? equalising_of(0, driven) : std::nullopt) {
            data.pressures[1] = (std::max)(0.0f, *ur);
        } else {
            data.pressures[1] = unknown;
        }
        data.pressures[2] = unknown;
        for (std::size_t i = 0; i < states.size() && i < drive_unit.cars.size(); ++i) {
            if (drive_unit.cars[i].definition && drive_unit.cars[i].definition->engine && states[i].main_reservoir > 0.0f) {
                data.pressures[2] = states[i].main_reservoir;
                break;
            }
        }
        data.pressures[3] = car ? (std::max)(0.0f, (std::max)(car->cylinder, car->independent)) : unknown;
        const auto next = signals_ ? signals_->ahead(drive_train) : simulation::SignalAhead{};
        data.signal = next.valid;
        if (next.valid) {
            data.signal_aspect = next.aspect;
            data.signal_distance = next.distance;
            if (signal_names_) data.signal_name = signal_names_(next.object);
        }
        for (const auto& station : stations_ahead(drive_unit)) {
            if (station.siding) continue;
            data.platform = true;
            data.platform_name = station.name;
            data.platform_distance = station.distance;
            break;
        }
        const auto seconds = static_cast<long>(std::fmod((std::max)(day_time_, 0.0), 86400.0));
        data.hour = static_cast<int>(seconds / 3600);
        data.minute = static_cast<int>(seconds / 60 % 60);
        data.second = static_cast<int>(seconds % 60);
        data.fps = ImGui::GetIO().Framerate;
        // The design's place: 62 px off the right edge, 41 px from the top;
        // its own plate, so no window padding, background or border (the
        // border is the light rectangle the default style draws around it).
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{0.0f, 0.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        if (begin_panel("##drive", drive_place_, 1.0f - (display.x > 0.0f ? 62.0f / display.x : 0.0f),
                        display.y > 0.0f ? 41.0f / display.y : 0.0f, 0.0f)) {
            draw_drive_panel(data);
        }
        end_panel(drive_place_);
        ImGui::PopStyleVar(2);
    }
    if (stations_panel_) {
        if (begin_panel("##stations", stations_place_, 1.0f - margin_x, 0.45f)) {
            if (!timetable_.empty() && unit == &units_.front()) {
                // A scenario's timetable: RTS shows it here when the train has one.
                draw_timetable(*unit);
            } else {
                hud::heading(tr("Stations ahead"));
                ImGui::Separator();
                if (!service_marks_loaded_) {
                    service_marks_loaded_ = true;
                    service_marks_ = remembered("f6_service_marks").value_or("0") == "1";
                }
                const auto stations = stations_ahead(*unit);
                if (stations.empty()) ImGui::TextDisabled(tr("none within 40 km"));
                // Two columns sized to the longest name: names never run into
                // the distances, which are right-aligned. Sidings in yellow, as
                // F7 and Track control draw them.
                if (!stations.empty() && ImGui::BeginTable("##stations_ahead", 2, ImGuiTableFlags_SizingFixedFit)) {
                    for (std::size_t k = 0; k < stations.size() && k < 12; ++k) {
                        const auto& [name, distance, siding] = stations[k];
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        if (siding) {
                            ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.1f, 1.0f), "%s", name.c_str());
                        } else {
                            ImGui::TextUnformatted(name.c_str());
                        }
                        ImGui::TableNextColumn();
                        char text[32];
                        std::snprintf(text, sizeof text, distance >= 1000.0 ? tr("in %.2f km") : tr("in %.0f m"),
                                      distance >= 1000.0 ? distance / 1000.0 : distance);
                        ImGui::TextUnformatted(text);
                    }
                    ImGui::EndTable();
                }
                ImGui::Separator();
                if (ImGui::Checkbox(tr("marks (%n ...)"), &service_marks_)) {
                    remember("f6_service_marks", service_marks_ ? "1" : "0");
                }
            }
        }
        end_panel(stations_place_);
    }
#endif
}

void TrainView::follow_train(const std::uint64_t id) {
    follow_id_ = id;
    follow_ = true;
}

void TrainView::jump_to_train(const std::uint64_t id) {
    follow_train(id);
    follow_chosen_ = id;
}

std::string TrainView::path_status(const std::uint64_t id) const {
    const auto* route = dispatcher_->route(id);
    const auto* progress = dispatcher_->progress(id);
    if (!route || !progress) return "no path";
    const auto& leg = route->legs[progress->leg];
    char text[256];
    if (!progress->on_route) return route->name + ": not on its path";
    if (progress->finished) return route->name + ": arrived";
    std::snprintf(text, sizeof text, tr("%s: leg %zu/%zu, %.0f of %.0f m, way reserved for %.0f m"), route->name.c_str(),
                  progress->leg + 1, route->legs.size(), progress->head, leg.length(),
                  (std::max)(0.0, progress->authority - progress->head));
    std::string result = text;
    if (progress->blocked_at) {
        result += ", waits at junction " + std::to_string(*progress->blocked_at);
        if (progress->blocked_by != 0) {
            const auto* other = find_unit(progress->blocked_by);
            result += " for " + (other ? other->name : "train " + std::to_string(progress->blocked_by));
        }
    }
    return result;
}

float TrainView::alpha() const noexcept {
    return static_cast<float>(std::clamp(accumulator_ / simulation::train_step, 0.0, 1.0));
}

// The car's bogie points between the last two steps, at the render time.
// Terrain height under a local point (bilinear between the tile samples),
// local metres; nothing where the tile is missing.
void TrainView::set_ground_tile(const std::int32_t tile_x, const std::int32_t tile_z, std::shared_ptr<const assets::HeightGrid> grid) const {
    if (grid) ground_tiles_[{tile_x, tile_z}] = std::move(grid);
    else ground_tiles_.erase({tile_x, tile_z});
    if (ground_) ground_->forget(tile_x, tile_z);
}

std::optional<float> TrainView::ground_height(const glm::vec3& point) const {
    const double absolute_x = static_cast<double>(origin_.tile_x) * simulation::tile_size + origin_.x + point.x;
    const double absolute_z = static_cast<double>(origin_.tile_z) * simulation::tile_size + origin_.z + point.z;
    const auto tile_x = static_cast<std::int32_t>(std::floor((absolute_x + simulation::tile_size * 0.5) / simulation::tile_size));
    const auto tile_z = static_cast<std::int32_t>(std::floor((absolute_z + simulation::tile_size * 0.5) / simulation::tile_size));
    // On the terrain's own triangles (assets::HeightField), as it is drawn;
    // the map editor's tiles first.
    if (!ground_)
        ground_ = std::make_unique<assets::HeightField>([this, route = assets::HeightField::route_tiles(*vfs_, route_)](const std::int32_t x, const std::int32_t z) {
            if (const auto it = ground_tiles_.find({x, z}); it != ground_tiles_.end()) return it->second;
            return route(x, z);
        });
    const auto height = ground_->height(tile_x, tile_z, absolute_x - static_cast<double>(tile_x) * simulation::tile_size,
                                        absolute_z - static_cast<double>(tile_z) * simulation::tile_size);
    if (!height) return std::nullopt;
    return *height - static_cast<float>(origin_.y);
}

// A car slid off the track: on along the line it left by, folded about its
// end towards the slide by its yaw, down on the ground (RTS 0x58A390:
// the body rests on what is under it; on the ballast 0.3 m below the rails
// where there is no terrain).
std::optional<TrainView::Pose> TrainView::slid_pose(const Unit& unit, const std::size_t i) const {
    const auto& states = unit.train->cars();
    if (i >= states.size()) return std::nullopt;
    const auto& state = states[i];
    if (state.derail != simulation::DerailKind::sliding || !state.slide_origin_set) return std::nullopt;
    const float lift = cars_lift(unit, i);
    const glm::vec3 up{0.0f, lift, 0.0f};
    auto front = local(state.slide_from.front) + up;
    auto rear = local(state.slide_from.rear) + up;
    auto along = front - rear;
    along.y = 0.0f;
    if (glm::length(along) > 0.01f) along = glm::normalize(along);
    front += along * state.slide;
    rear += along * state.slide;
    if (state.yaw != 0.0f) {
        const bool about_front = state.slide >= 0.0f;
        const auto pivot = about_front ? front : rear;
        const auto turn = glm::rotate(glm::mat4{1.0f}, state.yaw, glm::vec3{0.0f, 1.0f, 0.0f});
        const auto moved = glm::vec3{turn * glm::vec4{(about_front ? rear : front) - pivot, 0.0f}} + pivot;
        (about_front ? rear : front) = moved;
    }
    const auto settle = [&](glm::vec3& point, const float rail) {
        float y = rail - 0.3f;
        if (const auto ground = ground_height(point)) y = std::clamp(*ground + lift, rail - 6.0f, rail - 0.3f);
        point.y = y;
    };
    settle(front, local(state.slide_from.front).y + lift);
    settle(rear, local(state.slide_from.rear).y + lift);
    Pose pose;
    pose.front = front;
    pose.rear = rear;
    const float heading = std::atan2(front.x - rear.x, front.z - rear.z);
    pose.front_heading = pose.rear_heading = heading;
    return pose;
}

// A sliding car against the world's obstacles (RTS 0x58A630: objects with
// CollideFlags, bit 2 clear, their bounding sphere then their triangles;
// openRTS: half the sphere, ahead of the car): it stops and takes the hit.
void TrainView::collide_slides(renderer::ModelLibrary& library) {
    if (!obstacles_) return;
    for (auto& unit : units_) {
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < states.size() && i < unit.cars.size(); ++i) {
            const auto& state = states[i];
            if (state.derail != simulation::DerailKind::sliding || state.slide_speed == 0.0f) continue;
            const auto pose = slid_pose(unit, i);
            if (!pose) continue;
            const auto centre = (pose->front + pose->rear) * 0.5f;
            auto heading = pose->front - pose->rear;
            heading.y = 0.0f;
            if (glm::length(heading) < 0.01f) continue;
            heading = glm::normalize(heading) * (state.slide_speed > 0.0f ? 1.0f : -1.0f);
            const float half_length = glm::length(pose->front - pose->rear) * 0.5f + 2.0f;
            for (const auto& object : *obstacles_) {
                if (object.collide_flags == 0 || (object.collide_flags & 2u) != 0) continue;
                if (!object_collides(object.world_tile_x, object.world_tile_z, object.uid)) continue;
                if (object.kind != formats::WorldObjectKind::static_object && object.kind != formats::WorldObjectKind::collide_object) continue;
                auto* model = library.find(object.source_path);
                if (!model) continue;
                const auto bounds = model->bounds();
                if (bounds.radius <= 0.0f) continue;
                const auto at = glm::vec3{object.transform * glm::vec4{bounds.center, 1.0f}};
                auto to = at - centre;
                to.y = 0.0f;
                const float reach = bounds.radius * 0.5f + half_length;
                if (glm::dot(to, to) > reach * reach || glm::dot(to, heading) <= 0.0f) continue;
                const float m = unit.cars[i].definition->mass > 0.0f ? unit.cars[i].definition->mass : 50000.0f;
                const float force = m * std::abs(state.slide_speed) / 0.2f;
                const glm::vec3 turning{heading.z, 0.0f, -heading.x};
                const float side = glm::dot(to, turning) > 0.0f ? -1.0f : 1.0f;
                const float direction[3] = {side, 0.0f, state.slide_speed > 0.0f ? -1.0f : 1.0f};
                unit.train->stop_slide(i);
                unit.train->hit(i, force, direction, static_cast<float>(simulation::train_step));
                message_ = trf("a derailed car hit %s", std::string(object.source_path.filename()).c_str());
                break;
            }
        }
    }
}

float TrainView::cars_lift(const Unit& unit, const std::size_t car) const {
    return car < unit.cars.size() ? unit.cars[car].lift : default_lift;
}

TrainView::Pose TrainView::pose(const Unit& unit, const std::size_t car) const {
    const auto& now = unit.current[car];
    const auto& before = car < unit.previous.size() ? unit.previous[car] : now;
    const float t = alpha();
    const float lift = unit.cars[car].lift;
    const glm::vec3 up{0.0f, lift, 0.0f};
    return {
        .front = glm::mix(local(before.front), local(now.front), t) + up,
        .rear = glm::mix(local(before.rear), local(now.rear), t) + up,
        .front_heading = mix_angle(before.front.heading, now.front.heading, t),
        .rear_heading = mix_angle(before.rear.heading, now.rear.heading, t),
    };
}

glm::vec3 TrainView::car_velocity(const Unit& unit, const std::size_t car) const {
    if (!unit.train || car >= unit.current.size()) return glm::vec3{0.0f};
    const auto& states = unit.train->cars();
    if (car >= states.size()) return glm::vec3{0.0f};
    const auto here = pose(unit, car);
    const glm::vec3 along = here.front - here.rear;
    const float length = glm::length(along);
    return length > 1e-3f ? along / length * states[car].velocity : glm::vec3{0.0f};
}

glm::vec3 TrainView::listener_velocity() const {
    if (units_.empty()) return glm::vec3{0.0f};
    const Unit* followed = follow_id_ != 0 ? find_unit(follow_id_) : nullptr;
    if (!followed) followed = &units_.front();
    if (car_view_ != CarView::off) {
        if (followed->cars.empty()) return glm::vec3{0.0f};
        return car_velocity(*followed, car_view_ == CarView::head ? 0 : followed->cars.size() - 1);
    }
    if (viewing_inside()) return car_velocity(units_.front(), engineer_car_);
    if (follow_ && !followed->current.empty()) return car_velocity(*followed, 0);
    return glm::vec3{0.0f};
}

simulation::RailCondition TrainView::rails_now() const noexcept {
    using simulation::RailCondition;
    switch (rails_) {
    case 0: return RailCondition::rts;
    case 1: return simulation::rails_for_weather(weather_);
    case 2: return RailCondition::dry;
    case 3: return RailCondition::wet;
    case 4: return RailCondition::snow;
    case 5: return RailCondition::ice;
    default: return RailCondition::leaves;
    }
}

std::optional<glm::vec3> TrainView::eye_in_cab(const glm::vec3& eye) const {
    const auto* cab = engineer_cab();
    if (!viewing_inside() || !cab || units_.empty() || engineer_car_ >= units_.front().cars.size()) return std::nullopt;
    const auto body = body_pose(units_.front(), engineer_car_, false);
    if (!body) return std::nullopt;
    const glm::mat4 to_cab = glm::inverse(cab_to_scene_ ? *cab_to_scene_ : body->transform * cab->placement());
    return glm::vec3{to_cab * glm::vec4{eye, 1.0f}};
}

void TrainView::update(const SceneInput& given_input, ViewerCamera& camera, const float elapsed,
                       renderer::ModelLibrary& library, audio::AudioEngine* sound) {
    OPENRTS_ZONE("trains: update");
    camera_eye_ = camera.eye();
    // The frame the window will draw (the wheel on a cab's screen fits it in).
    frame_aspect_ = camera.aspect;
    frame_fov_ = camera.frame_fov;
    // While the car menu is open its window has the arrows and Enter.
    SceneInput menu_input;
    if (car_menu_) {
        menu_input = given_input;
        menu_input.walk_forward = menu_input.walk_back = menu_input.walk_left = menu_input.walk_right = false;
        menu_input.engineer_action = menu_input.engineer_action_ctrl = false;
    }
    const SceneInput& input = car_menu_ ? menu_input : given_input;
    frame_elapsed_ = elapsed;
    keyboard_ = given_input.keyboard;
    pad_keys_ = given_input.pad_keys;
    if (helper_enter_pending_ && helping_ && cab_) {
        helper_enter_pending_ = false;
        set_engineer(true);
        std::cout << tr("net: the helper goes into the engineer's cab (it has loaded)") << std::endl;
    }
    if (!helping_) helper_enter_pending_ = false;
    // OPENRTS_CHANGE_CAB=<car>:<seconds>[,<car>:<seconds>...] (automated
    // runs): the driven train's cab changed to that car (1..) at that time,
    // as walking there does, one change after another;
    // every 5 s each engine's main reservoir and the player's gauges.
    // OPENRTS_TEST_SWITCHES=<id>:<state>,... (automated runs): the player's
    // cab's switches put there once, 3 s after the train stands (the ЭПК key,
    // the КЛУБ's power, the 367's working position).
    // <id>:<state>[@<s>]: at that time (3 s without; a brake valve worked).
    if (static const char* switches = std::getenv("OPENRTS_TEST_SWITCHES"); switches && legacy_ && placed()) {
        static double since = 0.0;
        static std::set<std::size_t> done;
        since += elapsed;
        std::size_t index = 0;
        for (std::string rest = switches; !rest.empty(); ++index) {
            unsigned id = 0, state = 0;
            double at = 3.0;
            const int got = std::sscanf(rest.c_str(), "%u:%u@%lf", &id, &state, &at);
            if (got >= 2 && since >= at && !done.contains(index)) {
                done.insert(index);
                legacy_->set_switch(id, state);
                std::fprintf(stderr, "[test] %.0f s: switch %u -> %u\n", since, id, state);
            }
            const auto comma = rest.find(',');
            rest = comma == std::string::npos ? std::string{} : rest.substr(comma + 1);
        }
        // Once a second: the speed, the traction and the line at the
        // first electric car (what a DLL train pulls with, and on what).
        static double logged = 0.0;
        if (since - logged >= 1.0 && !units_.empty() && units_.front().train) {
            logged = since;
            const auto& cars = units_.front().train->cars();
            float force = 0.0f, power = 0.0f, brake = 0.0f, cylinder = 0.0f, handbrake = 0.0f;
            const simulation::CarState* line = nullptr;
            for (const auto& car : cars) {
                force += car.force;
                power += car.power;
                brake += car.brake_force;
                cylinder = (std::max)(cylinder, car.cylinder);
                handbrake = (std::max)(handbrake, car.handbrake);
                if (!line && car.line_voltage >= 0.0f) line = &car;
            }
            // The switches named, as the player's cab's DLL has them now
            // (a refusal leaves one where it was).
            std::string named;
            if (const auto* out = legacy_->output(legacy_->player())) {
                for (std::string rest = switches; !rest.empty();) {
                    const auto id = static_cast<std::size_t>(std::atoi(rest.c_str()));
                    if (id < out->switches.size()) named += " " + std::to_string(id) + "=" + std::to_string(out->switches[id].set_state);
                    const auto comma = rest.find(',');
                    rest = comma == std::string::npos ? std::string{} : rest.substr(comma + 1);
                }
                if (!named.empty()) named = "; car " + std::to_string(legacy_->player() + 1) + " switches" + named;
            }
            std::fprintf(stderr,
                         "[test] %.0f s: %.1f km/h, force %.1f kN, brake %.1f kN (pipe %.2f, cylinders up to %.2f, handbrake %.2f), "
                         "power %.0f kW, line %.0f V %.0f Hz %.1f A%s%s\n",
                         since, std::abs(cars.front().velocity) * 3.6f, force / 1000.0f, brake / 1000.0f, cars.front().pipe, cylinder,
                         handbrake, power / 1000.0f, line ? line->line_voltage : -1.0f, line ? line->line_frequency : 0.0f,
                         line ? line->line_current : 0.0f, line && line->line_burnt ? " burnt" : "", named.c_str());
        }
    }
    // OPENRTS_TEST_JOIN_AIR=<s> (automated runs of the network game): at that
    // time, from when the driven train stood, every joint of it whose
    // couplers hold gets its hoses, EP cable and end cocks joined, as by the
    // car menu (a coupling joins the couplers only).
    if (static const char* join = std::getenv("OPENRTS_TEST_JOIN_AIR"); join && !units_.empty() && units_.front().train && placed()) {
        static double since = 0.0;
        static bool done = false;
        since += elapsed;
        if (!done && since >= std::atof(join)) {
            done = true;
            auto& train = *units_.front().train;
            using Flags = simulation::Train::CarFlags;
            constexpr auto rear = static_cast<std::uint8_t>(simulation::pipe_hose_rear | simulation::charging_hose_rear |
                                                            simulation::ep_cable_rear | simulation::pipe_cock_rear);
            constexpr auto front = static_cast<std::uint8_t>(simulation::pipe_hose_front | simulation::charging_hose_front |
                                                             simulation::ep_cable_front | simulation::pipe_cock_front);
            std::size_t joined = 0;
            for (std::size_t i = 0; i + 1 < train.cars().size(); ++i) {
                const auto& cars = train.cars();
                if ((cars[i].coupler_open & simulation::coupler_open_rear) || (cars[i + 1].coupler_open & simulation::coupler_open_front)) continue;
                if (!(cars[i].pipe_ends & rear) && !(cars[i + 1].pipe_ends & front)) continue;
                train.set_car_flags(i, Flags::pipe_ends, rear, false);
                train.set_car_flags(i + 1, Flags::pipe_ends, front, false);
                ++joined;
            }
            std::fprintf(stderr, "[test] %.0f s: the air joined at %zu joints of %zu cars\n", since, joined, train.cars().size());
        }
    }
    // OPENRTS_TEST_CAB_PICK=<name>[:<dy>]@<s>[,...] (automated runs): at that
    // time the mouse's click from the cab's eye at the middle of switch
    // <name> where it is drawn, as pointer() takes it (a handle grabbed is
    // dragged dy pixels, y down, and let go; a button is let go 0.5 s
    // later); what the ray picked and the switch's state then and 2 s later
    // in the log (the VL10's armrests, clock winder and sun visors, testers
    // 2026-12-03).
    if (static const char* picks = std::getenv("OPENRTS_TEST_CAB_PICK"); picks && legacy_ && placed()) {
        static double since = 0.0;
        static std::size_t next = 0;
        static double release_at = -1.0;
        static std::vector<std::pair<double, std::uint32_t>> later; // when, switch id
        since += elapsed;
        const auto state_text = [&](const std::uint32_t id) {
            const auto* out = legacy_->output(legacy_->player());
            if (!out || id >= out->switches.size()) return std::string("no state");
            const auto& sw = out->switches[id];
            char text[96];
            std::snprintf(text, sizeof text, "state %u (set %u, frame %.2f, flags %x)", sw.state, sw.set_state, sw.current_frame, sw.flags);
            return std::string(text);
        };
        if (release_at >= 0.0 && since >= release_at) {
            legacy_->release();
            release_at = -1.0;
        }
        for (auto it = later.begin(); it != later.end();) {
            if (since < it->first) {
                ++it;
                continue;
            }
            std::fprintf(stderr, "[test] %.1f s: switch %u %s\n", since, it->second, state_text(it->second).c_str());
            it = later.erase(it);
        }
        auto* cab = viewing_inside() ? engineer_cab() : nullptr; // the camera in the cab
        std::size_t index = 0;
        for (std::string_view rest = picks; !rest.empty() && cab; ++index) {
            const auto comma = rest.find(',');
            const std::string item(rest.substr(0, comma));
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
            const auto at_sign = item.find('@');
            const double when = at_sign == std::string::npos ? 5.0 : std::atof(item.c_str() + at_sign + 1);
            if (index < next || since < when) continue;
            next = index + 1;
            std::string name = item.substr(0, (std::min)(item.find(':'), at_sign));
            const auto colon = item.find(':');
            const float dy = colon != std::string::npos && colon < at_sign ? static_cast<float>(std::atof(item.c_str() + colon + 1)) : 0.0f;
            // window/<name>: that InteriorWindow opened or shut, as Enter by it.
            if (name.starts_with("window/")) {
                const auto window = cab->find_window(name.substr(7));
                const bool was_open = window && cab->window_open(*window);
                const bool locked = window && cab->window_locked(*window);
                if (window && !locked) cab->toggle_window(*window);
                std::fprintf(stderr, "[test] %.1f s: %s %s\n", since, name.c_str(),
                             !window ? "not found" : locked ? "kept by its DLL" : was_open ? "shutting" : "opening");
                continue;
            }
            const auto& switches = cab->description().switches;
            std::size_t k = 0;
            const auto same = [](std::string_view a, std::string_view b) {
                return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
                       });
            };
            while (k < switches.size() && !same(switches[k].name, name)) ++k;
            const auto point = k < switches.size() ? cab->control_drawn_point(k) : std::nullopt;
            if (!point) {
                std::fprintf(stderr, "[test] %.1f s: pick %s: no such control drawn\n", since, name.c_str());
                continue;
            }
            // The camera's eye in cab coordinates, as pointer() takes it.
            glm::vec3 eye = cab->eye();
            if (const auto body = camera_eye_ && !units_.empty() && engineer_car_ < units_.front().cars.size()
                                      ? body_pose(units_.front(), engineer_car_, false)
                                      : std::nullopt) {
                const glm::mat4 to_scene = cab_to_scene_ ? *cab_to_scene_ : body->transform * cab->placement();
                eye = glm::vec3{glm::inverse(to_scene) * glm::vec4{*camera_eye_, 1.0f}};
            }
            // The camera not in the cab yet, or the control out of the mouse's
            // reach (a cab shape with both ends: the other end's): later.
            if (glm::distance(eye, *point) > 4.0f) {
                if (static std::size_t told = SIZE_MAX; told != index) {
                    told = index;
                    std::fprintf(stderr, "[test] %.1f s: pick %s waits: the control %.1f m from the eye\n", since, name.c_str(),
                                 glm::distance(eye, *point));
                }
                next = index;
                break;
            }
            const auto picked = cab->pick(eye, glm::normalize(*point - eye), 4.0f);
            std::fprintf(stderr, "[test] %.1f s: pick %s at (%.3f %.3f %.3f) from (%.3f %.3f %.3f): %s\n", since, name.c_str(), point->x,
                         point->y, point->z, eye.x, eye.y, eye.z,
                         !picked                        ? "nothing"
                         : !picked->control             ? "a display"
                         : picked->index < switches.size() ? switches[picked->index].name.c_str()
                                                           : "?");
            // A screen's object over it takes the click as the mouse's would.
            if (const auto* layout = cab->screen_layout()) {
                if (const auto screen = layout->pick(legacy_->output(legacy_->player()), eye, glm::normalize(*point - eye), 4.0f)) {
                    const bool takes = screen_takes_click(*screen, picked);
                    std::fprintf(stderr, "[test] %.1f s: pick %s: object %zu of the screen %u over it (it %s) %s the click\n", since,
                                 name.c_str(), screen->object, screen->display, screen->works ? "works" : "does nothing",
                                 takes ? "takes" : "leaves");
                    if (takes) continue;
                }
            }
            if (!picked || !picked->control || picked->index >= switches.size()) continue;
            const auto id = cab->description().root_switch(switches[picked->index].id);
            std::size_t root = picked->index;
            for (std::size_t j = 0; j < switches.size(); ++j) {
                if (switches[j].id == id) {
                    root = j;
                    break;
                }
            }
            std::fprintf(stderr, "[test] %.1f s: switch %u before: %s\n", since, id, state_text(id).c_str());
            if (legacy_->grab(id, cab->switch_frames_per_state(root))) {
                legacy_->drag(0.0f, dy);
                legacy_->drag_end();
            } else {
                legacy_->click(id, 0, false);
                release_at = since + 0.5;
            }
            later.emplace_back(since + 0.25, id); // a button still held
            later.emplace_back(since + 2.0, id);
            const auto& lines = legacy_->log_lines();
            for (auto line = lines.size() > 3 ? lines.end() - 3 : lines.begin(); line != lines.end(); ++line)
                std::fprintf(stderr, "[test] %.1f s: dll log: %s\n", since, line->c_str());
        }
    }
    // OPENRTS_TEST_OWN_STATE=<file>[@<s>] (automated runs): a network
    // game's kept state of the player's train put back, as its window does.
    if (static const char* kept = std::getenv("OPENRTS_TEST_OWN_STATE"); kept && placed() && !units_.empty() && units_.front().train) {
        static double since = 0.0;
        static bool done = false;
        since += elapsed;
        const std::string spec = kept;
        const auto at = spec.find('@');
        const double when = at == std::string::npos ? 10.0 : std::atof(spec.c_str() + at + 1);
        if (!done && since >= when) {
            done = true;
            std::ifstream in(spec.substr(0, at), std::ios::binary);
            std::ostringstream text;
            text << in.rdbuf();
            restore_own_state(units_.front().train->id(), text.str());
            std::fprintf(stderr, "[test] %.0f s: own state put back (%zu bytes)\n", since, text.str().size());
        }
    }
    // OPENRTS_DRIVE=<m/s> (automated runs): the player's train held at that speed.
    if (static const char* drive = std::getenv("OPENRTS_DRIVE"); drive && !units_.empty() && units_.front().train) {
        auto& tr = *units_.front().train;
        // <m/s>[:<until s>]: then slowing at 0.7 m/s² to a stand.
        static double drive_clock = 0.0;
        drive_clock += elapsed;
        float want = static_cast<float>(std::atof(drive));
        if (const char* colon = std::strchr(drive, ':'); colon && drive_clock >= std::atof(colon + 1)) want = 0.0f;
        const float v = tr.cars().front().velocity;
        tr.set_kinematic(true);
        tr.set_drive_acceleration(v < want ? 0.5f : v > want + 0.05f ? -0.7f : 0.0f);
    }
    // OPENRTS_TEST_END_COCK=<s> (automated runs): the Train window's brake
    // continuity check (the tail's end cock for 10 s) that long after the train is placed.
    if (static const char* hook = std::getenv("OPENRTS_TEST_END_COCK"); hook && placed() && !units_.empty() && units_.front().train) {
        static double clock = 0.0;
        static bool done = false;
        clock += elapsed;
        if (!done && clock >= std::atof(hook)) {
            done = true;
            const auto& train = *units_.front().train;
            const std::size_t last = train.cars().size() - 1;
            const auto driven = driven_car();
            const bool tail_front = driven != SIZE_MAX && driven > last / 2;
            start_end_cock_test(train.id(), tail_front ? 0 : last, tail_front);
            std::fprintf(stderr, "[test] %.0f s: the tail's end cock opened for the continuity check\n", clock);
        }
    }
    // OPENRTS_TEST_CAB_TRIGGER=<code>@<s>[,<code>@<s>...] (automated runs):
    // the code given to the cab sound of the car he drives from at that time
    // after the train is placed, as its DLL would (a radio call: a
    // scenario's SMSStream).
    if (static const char* hook = std::getenv("OPENRTS_TEST_CAB_TRIGGER"); hook && placed() && !units_.empty() && cab_car_ < units_.front().cars.size()) {
        static double clock = 0.0;
        static std::size_t next = 0;
        const double was = clock;
        clock += elapsed;
        std::size_t index = 0;
        for (std::string_view rest = hook; !rest.empty(); ++index) {
            const auto comma = rest.find(',');
            const std::string item(rest.substr(0, comma));
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
            const auto at = item.find('@');
            const double when = at == std::string::npos ? 0.0 : std::atof(item.c_str() + at + 1);
            if (index < next || was >= when || clock < when) continue;
            next = index + 1;
            const auto code = static_cast<std::uint32_t>(std::strtoul(item.c_str(), nullptr, 10));
            sounds_of(units_.front().cars[cab_car_]).cab_triggers.push_back(code);
            std::fprintf(stderr, "[test] %.0f s: cab trigger %u\n", clock, code);
        }
    }
    // Tests: the helper goes into car N's cab at T s ("N:T"), as by its
    // door from the ground (walk_up_to_cab, then in).
    if (static const char* hook = std::getenv("OPENRTS_TEST_HELPER_CAB"); hook && helping_) {
        static double clock = 0.0;
        static bool done = false;
        clock += elapsed;
        const auto colon = std::string_view(hook).find(':');
        const auto target = static_cast<std::size_t>(std::atoi(hook)) - 1;
        const double at = colon == std::string_view::npos ? 30.0 : std::atof(hook + colon + 1);
        if (!done && clock >= at) {
            done = true;
            auto* cab = take_engineer_cab(target);
            if (cab) engineer_.stand_by(*cab, 0);
            std::cout << "helper cab hook: to car " << target + 1 << (cab ? "" : ": no cab") << ", helper car now " << helper_car() + 1 << std::endl;
        }
    }
    if (static const char* hook = std::getenv("OPENRTS_CHANGE_CAB"); hook && !units_.empty() && units_.front().train) {
        static double clock = 0.0, logged = 0.0;
        static std::size_t changes = 0;
        clock += elapsed;
        // <car>:<seconds>[,<car>:<seconds>...]: one change after another
        // (into the other cab and back, 2026-12-21).
        std::size_t index = 0;
        for (std::string_view rest = hook; !rest.empty(); ++index) {
            const auto comma = rest.find(',');
            const std::string item(rest.substr(0, comma));
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
            if (index != changes) continue;
            const auto colon = item.find(':');
            const auto target = static_cast<std::size_t>(std::atoi(item.c_str())) - 1;
            const double at = colon == std::string::npos ? 30.0 : std::atof(item.c_str() + colon + 1);
            if (clock >= at) {
                ++changes;
                std::cout << "change cab hook: to car " << target + 1 << std::endl;
                change_cab(target);
            }
            break;
        }
        if (clock - logged >= 5.0) {
            logged = clock;
            std::cout << "change cab hook " << static_cast<int>(clock) << " s:";
            const auto& cars = units_.front().train->cars();
            for (std::size_t i = 0; i < cars.size(); ++i)
                std::cout << " car " << i + 1 << " MR " << cars[i].main_reservoir << " TM " << cars[i].pipe << " TC " << cars[i].cylinder;
            if (legacy_) {
                std::cout << "; player " << legacy_->player() + 1;
                if (const auto* out = legacy_->output(legacy_->player())) {
                    std::cout << " flags " << out->loco_flags << " gauges";
                    for (const std::size_t id : {20u, 21u, 22u, 23u})
                        if (id < out->displays.size()) std::cout << ' ' << id << '=' << out->displays[id].value;
                }
                for (std::size_t i = 0; i < cars.size(); ++i)
                    if (const auto* o = legacy_->output(i)) std::cout << " | car " << i + 1 << " flags " << o->loco_flags;
                if (const auto* shown = cab_state(legacy_->player())) {
                    std::cout << "; shown";
                    for (const std::size_t id : {20u, 21u, 22u, 23u})
                        if (id < shown->displays.size()) std::cout << ' ' << id << '=' << shown->displays[id].value;
                    if (const auto* asked = units_.front().train->demands_of(legacy_->player()))
                        std::cout << " cab_brakes " << (asked->cab_brakes ? 1 : 0);
                }
                // The open exterior doors of each car (by GlobalID, as the
                // DLLs left them): which side the cab's switches opened.
                std::cout << "; open doors";
                for (std::size_t i = 0; i < cars.size(); ++i) {
                    const auto* o = legacy_->output(i);
                    if (!o) continue;
                    const auto& groups = doors_of(units_.front().cars[i]).groups;
                    std::cout << " car " << i + 1 << (cars[i].flipped ? " (turned):" : ":");
                    for (std::size_t k = 0; k < o->doors.size(); ++k)
                        if (o->doors[k].set_state != 0) std::cout << ' ' << k << '/' << (k < groups.size() ? groups[k] : 0u);
                }
            }
            std::cout << std::endl;
        }
    }
    load_brake_choices();
    if (legacy_) legacy_->set_air(static_cast<trainplugin::DllAir>(dll_air_));
    if (legacy_) legacy_->set_own_brakes(own_brakes_ == 1, brake_numbers_ == 1);
    if (legacy_) legacy_->set_own_klub(own_klub_ == 1);
    if (network_ && network_->rail_joints().layout() != rail_joint_layout()) network_->set_rail_joint_layout(rail_joint_layout());
    // The rails' state (the Train window's choice, or the weather's).
    if (!rails_loaded_) {
        rails_loaded_ = true;
        rails_ = std::clamp(std::atoi(remembered("rails").value_or("1").c_str()), 0, 6);
        // On unless turned off (2026-11-18): MaDaDev's cars brake 98 kN each
        // whatever their weight, and the cast iron doubles it at a stop: the
        // light cars of an ЭД9М slid and wore flats, the heavy motor cars not
        // ("будто якорь скинул", testers).
        limit_brake_force_ = remembered("limit_brake_force").value_or("1") == "1";
        // The brakes' condition: in service (6) with the realistic air,
        // none with RTS's, until chosen (2026-11-18).
        const bool realistic = remembered("realistic_air").value_or("1") == "1";
        brake_condition_ = std::clamp(std::atoi(remembered("brake_condition").value_or(realistic ? "6" : "0").c_str()), 0, 10);
        brake_pressing_ = std::clamp(std::atoi(remembered("brake_pressing").value_or("100").c_str()), 50, 150);
    }
    const auto rails = rails_now();
    for (auto& unit : units_) {
        if (unit.train && unit.train->settings().body_motion != body_motion_model()) unit.train->set_body_motion(body_motion_model());
        if (unit.train) unit.train->set_switch_throws(switch_throws());
        if (unit.train) {
            unit.train->set_rails(rails);
            unit.train->set_limit_brake_force(limit_brake_force_);
            unit.train->set_brake_force_factor(static_cast<float>(brake_pressing_) / 100.0f);
            unit.train->set_freight_auto_mode(freight_auto_mode_ && realistic_air_);
            unit.train->set_physical_air(physical_air_ && realistic_air_);
            unit.train->set_derailment(derailment_now());
            // Each train its own cars' wear (a seed of its own, kept when
            // the condition changes).
            if (unit.train->brake_condition() != brake_condition_ || (brake_condition_ != 0 && unit.train->brake_seed() == 0)) {
                const auto seed = unit.train->brake_seed();
                unit.train->set_brake_condition(brake_condition_, seed != 0 ? seed : std::random_device{}() | 1u);
            }
        }
    }
    if (!pending_load_.empty()) {
        if (sound) stop_sound(*sound);
        const auto name = std::exchange(pending_load_, {});
        const auto error = load(name);
        message_ = error.empty() ? "loaded " + consist_ : error;
        if (error.empty()) pending_path_ = true;
    }
    if (!pending_situation_.empty()) {
        if (sound) stop_sound(*sound);
        const auto file = std::exchange(pending_situation_, {});
        const auto error = load_situation(file);
        const auto stem = file.stem().u8string();
        message_ = error.empty() ? trf("situation %s put back", std::string(stem.begin(), stem.end()).c_str()) : error;
        if (!error.empty()) std::cout << trf("situation: %s", error.c_str()) << std::endl;
    }
    if (pending_activity_) {
        if (sound) stop_sound(*sound);
        const auto activity = std::exchange(pending_activity_, nullptr);
        activity_ = activity;
        const auto error = start_activity(*activity, pending_activity_folder_);
        message_ = error.empty() ? trf("scenario %s", activity->name.c_str()) : error;
        if (!error.empty()) std::cout << trf("activity: %s", error.c_str()) << std::endl;
        activity_started_ = true;
        update_traffic(); // the traffic due at the start stands before the loading ends
    }
    if (!pending_trains_.empty()) {
        if (sound) stop_sound(*sound);
        auto trains = std::exchange(pending_trains_, {});
        const auto source = std::exchange(pending_trains_source_, {});
        const auto error = put_back(std::move(trains), source);
        message_ = error.empty() ? trf("%s: trains put on the track", source.c_str()) : error;
        if (!error.empty()) std::cout << source << ": " << error << std::endl;
    }
    if (!loaded()) {
        update_engineer(input, camera, elapsed, library); // on foot with no trains at all
        return;
    }
    update_traffic();
    request_models(library);
    fit_shapes(library);
    if (placement_check() && !placement_checked_ && placed() && units_.front().cars.size() >= 3
        && std::all_of(units_.front().cars.begin(), units_.front().cars.end(), [](const Car& car) { return car.fitted || car.shape.empty(); })) {
        placement_checked_ = true;
        const auto& unit = units_.front();
        auto& keys = selection_[unit.train->id()];
        for (const auto& car : unit.cars) keys.insert(car.key);
        keys.erase(unit.cars[1].key);
        // Chocks under both ends go into the file (2026-11-21, the common format).
        (void)set_train_chocks(unit.train->id(), 3);
        std::cout << "placement check: " << save_placement("zz_placement_check") << std::endl;
        (void)set_train_chocks(unit.train->id(), 0);
        const auto file = placement_folder() / "zz_placement_check.placement";
        if (const auto text = placement_text("zz_placement_check")) std::cout << "placement check: the file's first line: " << text->substr(0, text->find('\n')) << std::endl;
        std::cout << "placement check: " << preview_placement(file) << ", blocked " << (preview_blocked_ ? 1 : 0) << std::endl;
        if (!preview_units_.empty()) {
            const auto& head = preview_units_.front().train->cars();
            const auto& tail = preview_units_.back().train->cars();
            std::cout << "placement check: chocks in the preview: head " << ((head.front().chocks & simulation::chock_front) ? 1 : 0) << ", tail "
                      << ((tail.back().chocks & simulation::chock_rear) ? 1 : 0) << std::endl;
        }
        // The preview's cars, in order, against the picked ones (car 0, then 2..).
        std::vector<std::size_t> picked;
        for (std::size_t i = 0; i < unit.cars.size(); ++i)
            if (i != 1) picked.push_back(i);
        float worst = 0.0f;
        std::size_t k = 0, shown = 0;
        for (const auto& p : preview_units_) {
            for (std::size_t i = 0; i < p.cars.size() && i < p.current.size() && k < picked.size(); ++i, ++k) {
                const auto a = pose(p, i);
                const auto b = pose(unit, picked[k]);
                worst = (std::max)({worst, glm::distance(a.front, b.front), glm::distance(a.rear, b.rear)});
                ++shown;
            }
        }
        std::cout << "placement check: " << preview_units_.size() << " trains, " << shown << " cars shown, the worst " << worst
                  << " m from where they came from" << std::endl;
        clear_preview_units();
        preview_stock_.clear();
        preview_trains_.clear();
        selection_.clear();
        std::error_code fs_error;
        std::filesystem::remove(file, fs_error);
        // Track control's "Move it": 40 m back and where it was.
        if (const auto front = unit.train->front_end()) {
            const simulation::TrackLocation was{front->node(), front->offset(), front->forward()};
            auto back = *front;
            back.move(-40.0);
            const auto moved = move_train(unit.train->id(), {back.node(), back.offset(), back.forward()});
            const auto there = unit.train->front_end();
            const double off = there && there->node() == back.node() ? std::abs(there->offset() - back.offset()) : -1.0;
            std::cout << "placement check: moved 40 m back: " << (moved.empty() ? "ok" : moved) << ", " << off << " m off" << std::endl;
            const auto returned = move_train(unit.train->id(), was);
            std::cout << "placement check: moved back: " << (returned.empty() ? "ok" : returned) << std::endl;
        }
    }
    // A saved game: the trains' state once every car is fitted (the fitting
    // sets the car spacing), then the DLLs' once the host has the cars
    // (RTS: Init, then the saved state written over it).
    if (!pending_game_.empty() && pending_trains_.empty()) {
        // The trains whose shapes load (the far ones' never come: they wait
        // for no one); half a minute at most.
        const bool fitted = std::all_of(units_.begin(), units_.end(), [&](const Unit& u) {
            if (!train_near(u, train_load_range)) return true;
            return std::all_of(u.cars.begin(), u.cars.end(), [this](const Car& car) {
                return car.fitted || car.shape.empty() || (car.requested && !shape_loads_.contains(car.shape.key()));
            });
        });
        pending_game_wait_ += elapsed;
        if (fitted || pending_game_wait_ > 30.0f) {
            apply_saved_game();
            pending_game_wait_ = 0.0f;
        }
    }
    if (pending_game_.empty() && !pending_dlls_.empty()) {
        if (legacy_ && legacy_->alive()) {
            if (legacy_->restore_state(pending_dlls_)) {
                std::cout << trf("saved game: %zu DLL states put back", pending_dlls_.size()) << std::endl;
                pending_dlls_.clear();
            } else if (++pending_dll_tries_ > 100) {
                std::cout << tr("saved game: the DLLs' states could not be put back") << std::endl;
                pending_dlls_.clear();
            }
        } else if (++pending_dll_tries_ > 600) {
            std::cout << tr("saved game: no DLLs came up for the saved states") << std::endl;
            pending_dlls_.clear();
        }
    }
    if (pending_path_) {
        // Bogies of every car first: they set the car spacing on the track.
        const bool shapes_ready = std::all_of(units_.front().cars.begin(), units_.front().cars.end(), [this](const Car& car) {
            return car.fitted || car.shape.empty() || (car.requested && !shape_loads_.contains(car.shape.key()));
        });
        if (shapes_ready) {
            pending_path_ = false;
            if (paths_.empty()) {
                message_ = tr("the route has no paths: put the train with Track control (Ctrl+Alt+F7)");
            } else {
                const auto index = static_cast<std::size_t>(std::clamp(path_choice_, 0, static_cast<int>(paths_.size()) - 1));
                if (const auto error = place_on_path(paths_[index]); !error.empty()) {
                    message_ = error;
                    std::cout << trf("train: %s", error.c_str()) << std::endl;
                }
            }
        }
    }
    if (!placed()) return;
    if (start_view_ != StartView::none && !pending_path_ && units_.front().role == Role::driven) apply_start_view(camera);
    if (!save_when_placed_.empty() && !pending_path_) {
        const auto name = std::exchange(save_when_placed_, {});
        const auto error = save_situation(name);
        std::cout << (error.empty() ? trf("situation %s: saved, %zu trains", name.c_str(), units_.size())
                                    : trf("situation %s: %s", name.c_str(), error.c_str()))
                  << std::endl;
    }
    update_car_menu(camera.eye());
    if (input.toggle_follow) follow_ = !follow_;
    if (pending_uncouple_) {
        const auto index = *std::exchange(pending_uncouple_, std::nullopt);
        if (std::abs(driven().speed()) > 0.1) {
            message_ = tr("stop the train to uncouple");
        } else if (ask_cut(0, index, true, true)) {
            message_ = trf("uncoupling before car %zu: asked of the server", static_cast<std::size_t>(index + 1));
        } else {
            split(0, index, true, true);
            message_ = trf("uncoupled before car %zu (end cocks closed)", static_cast<std::size_t>(index + 1));
        }
    }
    if (pending_couple_ && !units_.empty()) {
        const bool front = *std::exchange(pending_couple_, std::nullopt);
        const auto& cars = units_.front().cars;
        const bool done = !cars.empty() && couple_standing(0, front ? 0 : cars.size() - 1, front);
        std::cout << "test: couple the driven train at its " << (front ? "front" : "rear") << ": "
                  << (done ? std::to_string(units_.front().cars.size()) + " cars" : message_) << std::endl;
        for (const auto& unit : units_) {
            const auto f = unit.train->front_end();
            const auto r = unit.train->rear_end();
            std::cout << "test:   " << unit.name << (unit.remote ? " (remote)" : "") << ": " << unit.cars.size() << " cars, front "
                      << (f ? std::to_string(f->node()) + " " + std::to_string(f->offset()) + (f->forward() ? " along" : " against") : "-")
                      << ", rear "
                      << (r ? std::to_string(r->node()) + " " + std::to_string(r->offset()) + (r->forward() ? " along" : " against") : "-")
                      << std::endl;
        }
    }
    // On foot the DLL's cab keys are on at once (the arrows walk him).
    if (legacy_) legacy_->set_on_foot(engineer_.active());
    const bool keys_live = cab_keys_live();
    if (keys_live) {
        apply_handles(input);
    } else {
        apply_handles(SceneInput{}); // a held handle position still springs back
    }
    // Where the engineer's eye is in his cab: a key works a CHECKDISTANCEONPRESS
    // switch within its Radius only (key_reaches: the desk he is at).
    const auto key_eye = eye_in_cab(camera.eye());
    // A key held works its switch again once per key delay (RTS's
    // config.ini KeyDelay, ms; 600 without it).
    key_clock_ += elapsed;
    std::vector<KeyEvent> keys;
    if (keys_live) {
        const float delay = rts_config_value(rts_config_, "keydelay").value_or(600.0f) * 0.001f;
        keys = cab_key_repeat_.step(input.keys, key_clock_, delay);
    } else {
        cab_key_repeat_.clear();
    }
    helper_clock_ += elapsed;
    // The engineer's cab comes 20 times a second: its switches' frames and
    // its gauges eased towards it here, not jumping (testers 2026-11-21).
    if (helping_) {
        const float k = 1.0f - std::exp(-elapsed * 25.0f);
        for (const auto& [car, got] : helper_outputs_) {
            auto [it, added] = helper_shown_.try_emplace(car, got);
            auto& shown = it->second;
            if (added) continue;
            auto switches = std::move(shown.switches);
            auto displays = std::move(shown.displays);
            shown = got;
            if (switches.size() == got.switches.size()) {
                for (std::size_t i = 0; i < switches.size(); ++i)
                    shown.switches[i].current_frame = switches[i].current_frame + (got.switches[i].current_frame - switches[i].current_frame) * k;
            }
            if (displays.size() == got.displays.size()) {
                for (std::size_t i = 0; i < displays.size(); ++i)
                    shown.displays[i].value = displays[i].value + (got.displays[i].value - displays[i].value) * k;
            }
        }
        std::erase_if(helper_shown_, [&](const auto& entry) { return !helper_outputs_.contains(entry.first); });
    } else {
        helper_shown_.clear();
    }
    if (helper_cab_) {
        // The keys of the cab he is at (the other section's, walked into).
        helper_cab_->set_remote_player(engineer_car_ != SIZE_MAX && helper_outputs_.contains(engineer_car_) ? engineer_car_ : cab_car_);
        helper_cab_->set_on_foot(engineer_.active());
        if (keys_live) {
            for (const auto& key : keys) helper_cab_->key(key, key_eye);
            // A NONFIXED switch let go (the horn's B): back to its rest, as
            // in his own cab (2026-11-30: it stayed pressed for a helper).
            helper_cab_->return_released(elapsed);
        } else if (keys_were_live_) {
            helper_cab_->release_keys();
        }
        helper_cab_->return_mouse(elapsed);
    } else if (legacy_) {
        if (keys_live) {
            for (const auto& key : keys) legacy_->key(key, key_eye);
            legacy_->return_released(elapsed);
        } else if (keys_were_live_) {
            legacy_->release_keys();
        }
        legacy_->return_mouse(elapsed);
    }
    if (native_ && keys_live) {
        // The native cab's AssignKey keys (presses, and again while held).
        for (const auto& key : keys) {
            if (!key.down) continue;
            const auto* cab = engineer_cab();
            for (const auto& b : native_bindings_) {
                if (b.key != key.key || b.shift != key.shift || b.ctrl != key.ctrl) continue;
                const auto* spec = cab ? cab->description().find_switch(b.id) : nullptr;
                if (spec && !key_reaches(*spec, key_eye)) continue;
                native_operate(b.id, b.direction);
            }
        }
    }
    keys_were_live_ = keys_live;
    if (keys_live && !keyboard_captured()) apply_default_systems(input);
    // A coupling being fixed (0x424488 counts the 120 s down).
    if (repair_) {
        repair_->left -= elapsed;
        if (repair_->left <= 0.0f) {
            if (auto* unit = find_unit(repair_->train); unit && repair_->car < unit->train->cars().size()) {
                unit->train->set_car_flags(repair_->car, simulation::Train::CarFlags::coupler_open,
                                           simulation::coupler_broken_front | simulation::coupler_broken_rear, false);
                message_ = trf("the coupling of car %zu is fixed", repair_->car + 1);
            }
            repair_.reset();
        }
    }
    step_end_cock_tests(elapsed);

    // The trains put down by now known to the signals before any steps
    // (set_signal_intake): also while time stands (the loading screen).
    if (signal_intake_) signal_intake_(trains());
    accumulator_ += (std::min)(elapsed, 0.25f);
    while (accumulator_ >= simulation::train_step) {
        accumulator_ -= simulation::train_step;
        ++steps_;
        // The cab as it stands before the step, to draw between (CabView::Blend).
        cab_before_car_ = SIZE_MAX;
        cab_air_before_valid_ = false;
        if (cab_car_ != SIZE_MAX && !units_.empty()) {
            if (const auto air = air_gauges(units_.front(), cab_car_)) {
                cab_air_before_ = *air;
                cab_air_before_valid_ = true;
            }
        }
        if (const auto* before = cab_car_ != SIZE_MAX ? cab_state(cab_car_) : nullptr) {
            cab_switch_frames_before_.resize(before->switches.size());
            for (std::size_t s = 0; s < before->switches.size(); ++s) cab_switch_frames_before_[s] = before->switches[s].current_frame;
            cab_display_values_before_.resize(before->displays.size());
            for (std::size_t d = 0; d < before->displays.size(); ++d) cab_display_values_before_[d] = before->displays[d].value;
            cab_before_car_ = cab_car_;
        }
        for (auto& unit : units_) {
            unit.previous = std::move(unit.current);
            unit.previous_travelled = std::move(unit.current_travelled);
            unit.previous_rolled = std::move(unit.current_rolled);
            unit.previous_body = std::move(unit.current_body);
        }
        feed_line();
        if (legacy_ && !units_.empty() && units_.front().role == Role::driven) {
            // The host's trains as the units are now (a change missed: again).
            if (!host_current()) reconsist_host();
            {
                OPENRTS_ZONE("trains: DLL world feed");
                feed_world(units_.front());
            }
            std::vector<const simulation::Train*> trains;
            std::vector<Unit*> host_units;
            for (auto& each : units_) {
                if (each.host_train == SIZE_MAX) continue;
                if (trains.size() <= each.host_train) {
                    trains.resize(each.host_train + 1, nullptr);
                    host_units.resize(each.host_train + 1, nullptr);
                }
                trains[each.host_train] = each.train.get();
                host_units[each.host_train] = &each;
            }
            std::vector<LegacyCab::Triggers> posted;
            {
                OPENRTS_ZONE("trains: DLL host step");
                legacy_->step(trains, posted);
            }
            take_dll_tape();
            spring_brake_handles();
            for (std::size_t t = 0; t < posted.size() && t < host_units.size(); ++t) {
                if (!host_units[t]) continue;
                auto& unit = *host_units[t];
                const auto& p = posted[t];
                // openRTS's САВПЭ beside a Usavp.dll kept for its ИТП: that
                // one's stop announcements, if it makes any, not played over
                // ours; nor its key beep (ours beeps on every key).
                std::vector<std::uint32_t> quiet_codes;
                if (t == 0 && legacy_->savpe_beside()) {
                    if (savpe_) quiet_codes = savpe_->announcement_codes();
                    if (savpe_panel_) quiet_codes.insert(quiet_codes.end(), savpe_beep_codes_.begin(), savpe_beep_codes_.end());
                    std::sort(quiet_codes.begin(), quiet_codes.end());
                }
                const auto* quiet = quiet_codes.empty() ? nullptr : &quiet_codes;
                for (std::size_t i = 0; i < p.aux.size() && i < unit.cars.size(); ++i) {
                    auto& pending = sounds_of(unit.cars[i]).aux_triggers;
                    if (pending.size() < p.aux[i].size()) pending.resize(p.aux[i].size());
                    const auto* engine = unit.cars[i].definition && unit.cars[i].definition->engine ? &*unit.cars[i].definition->engine : nullptr;
                    for (std::size_t k = 0; k < p.aux[i].size(); ++k) {
                        const bool savpe = quiet && engine && k < engine->aux_libraries.size() &&
                                           trainplugin::LegacyConsist::is_savpe_module(engine->aux_libraries[k].module);
                        for (const auto code : p.aux[i][k])
                            if (!savpe || !std::binary_search(quiet->begin(), quiet->end(), code)) pending[k].push_back(code);
                    }
                }
                for (std::size_t i = 0; i < p.exterior.size() && i < unit.cars.size(); ++i) {
                    auto& pending = sounds_of(unit.cars[i]).triggers;
                    pending.insert(pending.end(), p.exterior[i].begin(), p.exterior[i].end());
                }
                // The libraries' triggers of a cab a helper watches, for him.
                for (std::size_t i = 0; t == 0 && i < p.aux.size() && i < unit.cars.size(); ++i) {
                    const auto watched = helper_watched_until_.find(i);
                    if (watched == helper_watched_until_.end() || watched->second < helper_clock_) continue;
                    auto& sent = helper_aux_triggers_[i];
                    if (sent.size() < p.aux[i].size()) sent.resize(p.aux[i].size());
                    for (std::size_t k = 0; k < p.aux[i].size(); ++k) {
                        for (const auto code : p.aux[i][k]) sent[k].push_back(static_cast<std::uint16_t>(code));
                        if (sent[k].size() > 256) sent[k].erase(sent[k].begin(), sent[k].end() - 256);
                    }
                }
                for (std::size_t i = 0; i < p.cab.size() && i < unit.cars.size(); ++i) {
                    auto& pending = sounds_of(unit.cars[i]).cab_triggers;
                    pending.insert(pending.end(), p.cab[i].begin(), p.cab[i].end());
                    // A helper watching this cab hears them too (helper_output).
                    if (t != 0 || p.cab[i].empty()) continue;
                    if (const auto watched = helper_watched_until_.find(i);
                        watched != helper_watched_until_.end() && watched->second >= helper_clock_) {
                        auto& sent = helper_triggers_[i];
                        for (const auto code : p.cab[i]) sent.push_back(static_cast<std::uint16_t>(code));
                        if (sent.size() > 256) sent.erase(sent.begin(), sent.end() - 256);
                    }
                }
            }
        }
        take_sound_variables();
        step_trains();
        // The native plugin's sounds and messages.
        if (native_ && native_car_ < units_.front().cars.size()) {
            auto& car = units_.front().cars[native_car_];
            for (const auto t : native_->take_sounds(false)) sounds_of(car).triggers.push_back(t);
            for (const auto t : native_->take_sounds(true)) sounds_of(car).cab_triggers.push_back(t);
            for (auto& m : native_->take_messages()) message_ = std::move(m);
            if (native_->failed()) drop_failed_native();
        }
        collide_slides(library);
        for (auto& unit : units_) {
            unit.current = unit.train->placements();
            unit.current_travelled.resize(unit.train->cars().size());
            for (std::size_t i = 0; i < unit.current_travelled.size(); ++i) {
                unit.current_travelled[i] = unit.train->cars()[i].travelled;
            }
            if (unit.previous.size() != unit.current.size()) unit.previous = unit.current;
            if (unit.previous_travelled.size() != unit.current_travelled.size()) unit.previous_travelled = unit.current_travelled;
            unit.take_rolled();
            if (unit.previous_rolled.size() != unit.current_rolled.size()) unit.previous_rolled = unit.current_rolled;
            unit.take_body();
            if (unit.previous_body.size() != unit.current_body.size()) unit.previous_body = unit.current_body;
        }
        update_tape();
        update_cassette();
        report_accelerators();
    }
    update_timetable(input, elapsed);

    const Unit* followed = follow_id_ != 0 ? find_unit(follow_id_) : nullptr;
    if (!followed) followed = &units_.front();
    if (follow_ && car_view_ == CarView::off && !followed->current.empty()) {
        // From the interpolated head car, as it is drawn.
        const auto head = pose(*followed, 0);
        glm::vec3 forward = head.front - head.rear;
        forward.y = 0.0f;
        if (glm::length(forward) > 0.01f) forward = glm::normalize(forward);
        camera.fly = true;
        camera.position = head.front - forward * 22.0f + glm::vec3{0.0f, 6.0f, 0.0f};
        camera.yaw = std::atan2(forward.x, forward.z) + pi;
        camera.pitch = 0.12f;
        if (free_after_look_) {
            free_after_look_ = false;
            follow_ = false;
        }
    }
    if (car_view_ != CarView::off) {
        // The car view (F3): the engineer stays where he is, with his own
        // camera, not walking or opening anything; the camera orbits the car.
        SceneInput still = input;
        still.walk_forward = still.walk_back = still.walk_left = still.walk_right = false;
        still.engineer_action = still.engineer_action_ctrl = false;
        still.cab_window = still.head_out = false;
        update_engineer(still, person_camera_, elapsed, library);
        update_car_view(camera);
    } else {
        update_engineer(input, camera, elapsed, library);
    }
    if (native_) {
        // The native cab as the 3-D cab reads a DLL's: switches by .sd ID,
        // displays' values and states.
        const auto& controls = native_->cab().controls();
        native_output_.switches.resize(controls.size());
        for (std::size_t k = 0; k < controls.size(); ++k) {
            auto& s = native_output_.switches[k];
            s.state = static_cast<std::uint32_t>(std::lround((std::max)(controls[k].state, 0.0f)));
            s.set_state = static_cast<std::uint32_t>(std::lround((std::max)(controls[k].target, 0.0f)));
            s.current_frame = controls[k].frame;
        }
        const auto& indicators = native_->cab().indicators();
        native_output_.displays.resize(indicators.size());
        for (std::size_t k = 0; k < indicators.size(); ++k) {
            native_output_.displays[k].value = indicators[k].value;
            native_output_.displays[k].state = indicators[k].state;
        }
        native_output_.panto_raised = static_cast<std::uint8_t>(native_->outputs().pantographs);
        native_output_.cab_aspect = signal_aspect(units_.front());
    }
    if (auto* cab = engineer_cab()) cab->step_displays(elapsed);
    update_pantographs(elapsed);
    // Other computers' derailed cars fall on here (about 0.9 rad/s).
    for (auto& unit : units_)
        if (unit.remote && unit.train) unit.train->ease_shown_derail(elapsed, 0.9f);
    update_exterior_doors(elapsed);
    spin_slipping_wheels(elapsed);
    // A flat on the player's train: told once it is 1 mm deep.
    if (!units_.empty() && units_.front().role == Role::driven) {
        auto& unit = units_.front();
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            const float flat = (std::max)(states[i].flat[0], states[i].flat[1]);
            auto& car = unit.cars[i];
            if (flat >= 1.0f && !car.flat_told) {
                car.flat_told = true;
                message_ = trf("car %zu: a wheel flat of %.1f mm: it knocks each turn (the car menu changes the wheel sets)", i + 1, flat);
                std::cout << trf("car %zu: a wheel flat of %g mm", i + 1, static_cast<double>(flat)) << std::endl;
            } else if (flat < 1.0f) {
                car.flat_told = false;
            }
        }
    }
    update_lights(elapsed, input.light_eye.value_or(camera.eye()));
    update_listener(camera);
    post_cab_sounds();
    update_savpe(elapsed, sound);
    if (sound) {
        update_sound(elapsed, camera, *sound);
    } else {
        // Silent (--no-sound): what the DLLs post must not pile up.
        retired_sounds_.clear();
        for (auto& unit : units_) {
            for (auto& car : unit.cars) {
                sounds_of(car).events.clear();
                sounds_of(car).triggers.clear();
                sounds_of(car).cab_triggers.clear();
                sounds_of(car).aux_triggers.clear();
                sounds_of(car).flats.clear();
            }
        }
    }
}

// The engineer (engineer.hpp): seated in the cab, walking about it, or
// outside; the camera is his eye. Arrows walk, Enter stands up, sits down,
// opens a door or climbs in.
void TrainView::set_origin(const formats::RoutePosition& origin) {
    // A point fixed in the world moves in scene coordinates by the old origin minus the new one.
    const glm::vec3 delta{
        static_cast<float>((origin_.tile_x - origin.tile_x) * simulation::tile_size + origin_.x - origin.x),
        static_cast<float>(origin_.y - origin.y),
        static_cast<float>((origin_.tile_z - origin.tile_z) * simulation::tile_size + origin_.z - origin.z),
    };
    origin_ = origin;
    engineer_.shift(delta);
}

void TrainView::gather_walk_world(const glm::vec3& around, renderer::ModelLibrary& library) {
    constexpr float reach = 25.0f;
    // Car bodies near him.
    walk_cars_.clear();
    for (const auto& unit : units_) {
        if (unit.current.empty()) continue;
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size(); ++i) {
            const auto& def = *unit.cars[i].definition;
            const float half_length = def.length > 1.0f ? def.length * 0.5f : 10.0f;
            const auto here = local(unit.current[i].front);
            if (glm::distance(glm::vec2{here.x, here.z}, glm::vec2{around.x, around.z}) > reach + 2.0f * half_length) continue;
            const auto body = body_pose(unit, i);
            if (!body) continue;
            walk_cars_.push_back({.inverse = glm::inverse(body->transform),
                                  .half_width = (def.width > 1.0f ? def.width : 3.1f) * 0.5f,
                                  .half_length = half_length,
                                  .height = def.height > 1.0f ? def.height : 4.5f});
        }
    }
    // The world's objects near him, their surfaces read aside (a few at a time).
    walk_objects_near_.clear();
    walk_boxes_near_.clear();
    if (!walk_objects_ || !obstacles_) return;
    std::size_t in_flight = 0;
    std::size_t box_reads = 0;
    for (auto& [path, entry] : walk_meshes_) {
        if (!entry.loading.valid()) continue;
        if (entry.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            entry.mesh = core::guarded_job([&] { return entry.loading.get(); }, [](const std::string&) { return std::shared_ptr<CabCollision>(); });
        } else {
            ++in_flight;
        }
    }
    for (const auto& object : *obstacles_) {
        if (!object_collides(object.world_tile_x, object.world_tile_z, object.uid)) continue;
        const glm::vec3 at{object.transform[3]};
        if (const auto* model = library.find(object.source_path); model && model->bounds().radius > 0.0f) {
            const auto bounds = model->bounds();
            const glm::vec3 centre{object.transform * glm::vec4{bounds.center, 1.0f}};
            if (glm::distance(glm::vec2{centre.x, centre.z}, glm::vec2{around.x, around.z}) > reach + bounds.radius) continue;
        } else if (glm::distance(glm::vec2{at.x, at.z}, glm::vec2{around.x, around.z}) > reach + 60.0f) {
            continue; // until the model says how big it is
        }
        const std::string key(object.source_path.str());
        // RTS walks the ground among an object's boxes (ESD_Complex, else
        // ESD_Bounding_Box; 0x4322F0): an object that has them is walked so,
        // its surfaces not read (the Osvstozar4 mast's 30 boxes, its ladder).
        auto boxes = walk_boxes_.find(key);
        if (boxes == walk_boxes_.end()) {
            if (box_reads >= 16) continue;
            ++box_reads;
            std::shared_ptr<const std::vector<formats::WalkBox>> read;
            if (auto sd = formats::load_shape_description(*vfs_, formats::shape_description(*vfs_, object.source_path));
                sd.ok() && !sd.value->boxes.empty()) {
                read = std::make_shared<const std::vector<formats::WalkBox>>(std::move(sd.value->boxes));
            }
            boxes = walk_boxes_.emplace(key, std::move(read)).first;
        }
        if (boxes->second) {
            walk_boxes_near_.push_back(
                {.boxes = boxes->second.get(), .transform = object.transform, .inverse = glm::inverse(object.transform)});
            continue;
        }
        auto it = walk_meshes_.find(key);
        if (it == walk_meshes_.end()) {
            if (in_flight >= 6) continue;
            ++in_flight;
            WalkMesh entry;
            entry.loading = std::async(std::launch::async, [vfs = vfs_, path = object.source_path] {
                const core::LoadSlot load_slot; // the loading threads' budget
                return CabCollision::load(*vfs, path, true);
            });
            walk_meshes_.emplace(key, std::move(entry));
            continue;
        }
        if (!it->second.mesh || it->second.mesh->empty()) continue;
        walk_objects_near_.push_back(
            {.mesh = it->second.mesh.get(), .transform = object.transform, .inverse = glm::inverse(object.transform)});
    }
}

std::optional<float> TrainView::walk_floor(const glm::vec3& at) const {
    constexpr float step = 0.4f;
    std::optional<float> best = ground_height(at);
    static const std::vector<std::uint8_t> none;
    for (const auto& object : walk_objects_near_) {
        const glm::vec3 p{object.inverse * glm::vec4{at, 1.0f}};
        const glm::vec3 top{object.inverse * glm::vec4{at + glm::vec3{0.0f, step, 0.0f}, 1.0f}};
        const auto floor = object.mesh->floor(p.x, p.z, -1e6f, top.y, none);
        if (!floor) continue;
        const float y = glm::vec3{object.transform * glm::vec4{p.x, *floor, p.z, 1.0f}}.y;
        if (y > at.y + step + 0.01f) continue;
        if (!best || y > *best) best = y;
    }
    return best;
}

bool TrainView::walk_blocked(const glm::vec3& from, const glm::vec3& to) const {
    constexpr float radius = 0.25f;
    for (const auto& car : walk_cars_) {
        auto inside = [&](const glm::vec3& p) {
            const glm::vec3 l{car.inverse * glm::vec4{p, 1.0f}};
            return std::abs(l.x) < car.half_width + radius && std::abs(l.z) < car.half_length + radius && l.y > -1.5f
                   && l.y < car.height;
        };
        if (inside(to) && !inside(from)) return true;
    }
    if (walk_objects_near_.empty()) return false;
    glm::vec3 ahead = to - from;
    ahead.y = 0.0f;
    const float length = glm::length(ahead);
    if (length < 1e-5f) return false;
    ahead /= length;
    static const std::vector<std::uint8_t> none;
    for (const auto& object : walk_objects_near_) {
        for (const float h : {0.45f, 0.95f, 1.45f}) {
            const glm::vec3 lift{0.0f, h, 0.0f};
            const glm::vec3 a{object.inverse * glm::vec4{from + lift, 1.0f}};
            const glm::vec3 b{object.inverse * glm::vec4{to + ahead * radius + lift, 1.0f}};
            if (object.mesh->crosses(a, b, none)) return true;
        }
    }
    return false;
}

void TrainView::update_engineer(const SceneInput& input, ViewerCamera& camera, const float elapsed,
                                renderer::ModelLibrary& library) {
    // A test turned his head (stand_at_passage): the camera that way.
    if (const auto d = std::exchange(look_once_, std::nullopt); d && glm::length(*d) > 1e-4f) {
        const glm::vec3 n = glm::normalize(*d);
        camera.yaw = std::atan2(-n.x, -n.z);
        camera.pitch = std::asin(std::clamp(-n.y, -1.0f, 1.0f));
    }
    look_ = camera.forward();
    if (!engineer_.active()) return;
    if (door_pick_test() && door_pick_stage_ < 4 && cab_ && cab_->loaded()) {
        door_pick_time_ += elapsed;
        if (door_pick_stage_ == 0 && door_pick_time_ > 2.0f) {
            std::cout << "door pick, closed:\n" << cab_->door_pick_report(cab_->eye() + glm::vec3{0.0f, 0.75f, 0.0f}) << std::flush;
            const auto& doors = cab_->description().doors;
            for (std::size_t j = 0; j < doors.size(); ++j)
                if (doors[j].can_be_opened && doors[j].parent < 0 && cab_->door_animated(j)) cab_->set_door(j, true);
            door_pick_stage_ = 1;
            door_pick_time_ = 0.0f;
        } else if (door_pick_stage_ == 1 && door_pick_time_ > 5.0f) {
            std::cout << "door pick, open:\n" << cab_->door_pick_report(cab_->eye() + glm::vec3{0.0f, 0.75f, 0.0f}) << std::flush;
            for (std::size_t j = 0; j < cab_->description().doors.size(); ++j) cab_->set_door(j, false);
            door_pick_stage_ = 2;
            door_pick_time_ = 0.0f;
        } else if ((door_pick_stage_ == 2 && door_pick_time_ > 4.0f) || (door_pick_stage_ == 3 && door_pick_time_ > 4.0f)) {
            // The car's outer doors from 1.5 m off its side, at each one's
            // middle as drawn: clicked once (stage 2), then looked at open.
            const auto& car = units_.front().cars[cab_car_];
            const auto body = body_pose(units_.front(), cab_car_, false);
            const auto* data = car_mesh(car.shape);
            if (body && data) {
                std::vector<glm::vec3> lo, hi;
                data->mesh.node_bounds(data->rig.nodes.size(), lo, hi);
                std::cout << "door pick, outer doors" << (door_pick_stage_ == 2 ? ", clicked" : ", after") << ":\n";
                const auto& car_doors = doors_of(car).doors;
                for (std::size_t k = 0; k < car_doors.size() && k < car.door_nodes.size(); ++k) {
                    const auto& door = car_doors[k];
                    const auto& drawn = car.door_nodes[k];
                    if (drawn.node < 0 || static_cast<std::size_t>(drawn.node) >= lo.size()) continue;
                    const auto n = static_cast<std::size_t>(drawn.node);
                    if (lo[n].x > hi[n].x) {
                        std::cout << "outer door " << door.name << ": no surfaces of its own\n";
                        continue;
                    }
                    glm::vec3 centre = (lo[n] + hi[n]) * 0.5f;
                    if (door.open > 0.0f && drawn.last_frame > 0.0f)
                        centre = glm::vec3{CabCollision::pose_of(data->rig, drawn.node, door.open * drawn.last_frame) * glm::vec4{centre, 1.0f}};
                    const glm::vec3 eye_car = centre + glm::vec3{centre.x >= 0.0f ? 1.5f : -1.5f, 0.0f, 0.0f};
                    const glm::vec3 eye{body->transform * glm::vec4{eye_car, 1.0f}};
                    const glm::vec3 at{body->transform * glm::vec4{centre, 1.0f}};
                    door_hover_.reset();
                    outer_door_pointer(eye, glm::normalize(at - eye), door_pick_stage_ == 2);
                    std::cout << "outer door " << door.name << " (open " << door.open << "): " << (door_hover_ ? door_hover_->text : "nothing")
                              << "\n";
                }
                std::cout << std::flush;
                door_hover_.reset();
                ++door_pick_stage_;
                door_pick_time_ = 0.0f;
            } else if (door_pick_time_ > 30.0f) {
                std::cout << "door pick, outer doors: the car's shape not read" << std::endl;
                door_pick_stage_ = 4;
            }
        }
    }
    if (!engineer_configured_) {
        engineer_configured_ = true;
        if (!rts_config_.empty()) {
            engineer_.configure(rts_config_);
        } else {
            for (const auto* name : {"RTS/config.ini", "config.ini"}) {
                const auto path = core::VirtualPath::parse(name);
                const auto bytes = path ? vfs_->read(*path) : std::nullopt;
                if (!bytes) continue;
                engineer_.configure(*bytes);
                break;
            }
        }
    }
    EngineerControls controls{.forward = input.walk_forward,
                                    .back = input.walk_back,
                                    .left = input.walk_left,
                                    .right = input.walk_right,
                                    .run = input.walk_run,
                                    .slow = input.walk_slow,
                                    .action = input.engineer_action,
                                    .action_ctrl = input.engineer_action_ctrl,
                                    .window = input.cab_window,
                                    .head_out = input.head_out,
                                    .crouch = input.walk_crouch};
    const Outdoors outdoors{
        .floor = [this](const glm::vec3& p) { return walk_floor(p); },
        .blocked = [this](const glm::vec3& from, const glm::vec3& to) { return walk_blocked(from, to); },
        .boxes = [this](const glm::vec3& from, const glm::vec3& to, const float height) {
            return step_among_boxes(walk_boxes_near_, from, to, height);
        },
    };
    board_prompt_.clear();
    // On a car's outside (RTS mode 6): its walkways, ladders, doors.
    if (engineer_.mode() == Engineer::Mode::on_car) {
        follow_ = false;
        const auto at = outside_car_ ? find_car(*outside_car_) : std::nullopt;
        auto outside = at ? car_outside(at->first, at->second) : std::nullopt;
        if (outside) {
            gather_walk_world(glm::vec3{outside->transform[3]}, library);
            engineer_.update_on_car(*outside, controls, outdoors, elapsed, camera);
            carry_out(engineer_.take_event());
            if (engineer_.mode() != Engineer::Mode::on_car) outside_car_.reset();
            look_ = camera.forward();
            return;
        }
        // The car went away: on the ground under him.
        outside_car_.reset();
        engineer_.stand_outside(camera.eye() - glm::vec3{0.0f, engineer_.eye_height(), 0.0f});
    }
    // On the ground by a car's ladder or steps (RTS 0x414D24): Ctrl+Enter
    // takes them (0x431F88), up onto its outside.
    bool at_ladder = false;
    // The dispatcher walks, gets into no train nor onto one (2026-11-21).
    if (engineer_.mode() == Engineer::Mode::outside && !engineer_.passing() && !console_) {
        const glm::vec3 eye = engineer_.feet() + glm::vec3{0.0f, engineer_.eye_height(), 0.0f};
        if (const auto ladder = ladder_target(eye, camera.forward())) {
            if (auto outside = car_outside(ladder->unit, ladder->car, false)) {
                at_ladder = true;
                const glm::vec3 feet_car{glm::inverse(outside->transform) * glm::vec4{engineer_.feet(), 1.0f}};
                board_prompt_ = Engineer::ladder_prompt(*outside, ladder->ladder, feet_car);
                if (input.engineer_action && input.engineer_action_ctrl) {
                    engineer_.climb(*outside, ladder->ladder);
                    outside_car_ = units_[ladder->unit].cars[ladder->car].key;
                    board_prompt_.clear();
                    look_ = camera.forward();
                    return;
                }
            }
        }
    }
    // At the door of another cab: of the driven train (the far end of a
    // multiple unit) or of another train of his (the network's own). The
    // same prompt as at his own cab; Enter makes that cab his (and the train
    // the driven one), and the same Enter then opens the door or climbs in
    // as into any cab.
    if (engineer_.mode() == Engineer::Mode::outside && !at_ladder && !console_) {
        if (const auto target = board_target(engineer_.feet())) {
            if (const auto* unit = find_unit(target->train); unit && target->car < unit->cars.size()) {
                if (const auto it = board_cabs_.find(unit->cars[target->car].key); it != board_cabs_.end() && it->second) {
                    board_prompt_ = Engineer::get_on_prompt(*it->second, target->door);
                }
            }
            if (input.engineer_action) {
                const auto* boarded = find_unit(target->train);
                // The train he is an owner of, a helper or a guest on (the
                // server has him aboard still, out on foot): back into its
                // cab as into his own, not "another player drives this
                // train" (2026-12-12: an owner out of another's ЧМЭ3 could
                // not climb back in).
                if (is_player(target->train) || (helping_ && target->train == helping_)) {
                    walk_up_to_cab(target->car, engineer_.feet());
                } else if (boarded && boarded->remote) {
                    // Another's train: the server says whether he comes aboard.
                    const auto& doors = doors_of(boarded->cars[target->car]);
                    guest_asks_.push_back({target->train, target->car, doors.group_sent_open(1) || doors.group_sent_open(2)});
                    message_ = tr("Asking to come aboard...");
                } else if (const auto problem = board(target->train, target->car, false); !problem.empty()) {
                    message_ = tr(problem.c_str());
                    return;
                }
                board_prompt_.clear();
            }
        }
    }
    // By a switch on foot (RTS 0x414D24, 0x4121BC): Enter throws it to its
    // next branch. Not where Enter already has a door or a ladder.
    if (engineer_.mode() == Engineer::Mode::outside && !engineer_.passing() && !at_ladder && board_prompt_.empty()
        && engineer_.prompt().empty()) {
        const glm::vec3 eye = engineer_.feet() + glm::vec3{0.0f, engineer_.eye_height(), 0.0f};
        if (const auto node = junction_at_hand(eye)) {
            board_prompt_ = tr("Enter: throw the switch");
            if (input.engineer_action && !input.engineer_action_ctrl) {
                throw_by_hand(*node);
                controls.action = false;
            }
        }
    }
    auto* cab = engineer_cab();
    if (!cab || units_.empty() || engineer_car_ >= units_.front().cars.size()) {
        // No cab of his: walking goes on outside (the player's, not the
        // train's); inside a cab that went away he is out of it.
        if (engineer_.mode() != Engineer::Mode::outside) {
            set_engineer(false);
            return;
        }
        follow_ = false;
        gather_walk_world(engineer_.feet(), library);
        engineer_.update_on_foot(controls, outdoors, elapsed, camera);
        look_ = camera.forward();
        return;
    }
    const auto& unit = units_.front();
    if (unit.current.empty()) return;
    const auto body = body_pose(unit, engineer_car_, false);
    if (!body) return;
    follow_ = false;
    // On his feet only (seated, the passing world needs no surfaces read).
    if (engineer_.mode() == Engineer::Mode::seated) {
        walk_cars_.clear();
        walk_objects_near_.clear();
    } else {
        gather_walk_world(engineer_.mode() == Engineer::Mode::outside ? engineer_.feet() : camera.eye(), library);
    }
    {
        // The cab's doors with the car's way of the same name (RTS 0x4310B0 /
        // 0x431270): in up the steps and out down them.
        std::vector<bool> ways(cab->description().doors.size(), false);
        if (const auto& outside = unit.cars[engineer_car_].outside) {
            const auto& doors = outside->door_details;
            const bool any_way = std::any_of(doors.begin(), doors.end(), [](const auto& d) { return !d.trajectory.empty(); });
            for (std::size_t d = 0; d < ways.size(); ++d) {
                const auto& cab_door = cab->description().doors[d];
                const auto name = lower(cab_door.name);
                bool named = false;
                for (const auto& door : doors) {
                    if (lower(door.name) != name) continue;
                    named = true;
                    if (!door.trajectory.empty()) ways[d] = true;
                    // A leaf without a way: its parent's (climb_in).
                    else if (door.parent >= 0 && static_cast<std::size_t>(door.parent) < doors.size()
                             && !doors[static_cast<std::size_t>(door.parent)].trajectory.empty())
                        ways[d] = true;
                }
                // None of that name: the nearest door with a way (climb_in), for
                // an outer door of a salon borrowed from another car.
                const bool outer = lower(cab_door.from) == "exterior" || lower(cab_door.to) == "exterior";
                if (!named && any_way && cab_door.has_position && outer) ways[d] = true;
            }
        }
        engineer_.set_door_ways(std::move(ways));
    }
    engineer_.update(*cab, controls, body->transform * cab->placement(), outdoors, elapsed, camera);
    carry_out(engineer_.take_event());
    if (engineer_.mode() == Engineer::Mode::on_car) {
        look_ = camera.forward();
        return;
    }
    // RTS moves the cab camera by the body's offsets on its springs and draws
    // the cab without them (0x424488): the cab sways around the driver.
    // openRTS's head on its neck nods and leans on top (head_motion()).
    if (engineer_.inside()) {
        camera.position += sway_offset(unit, engineer_car_, camera.position);
        // A screen of the cab holding the eye keeps the head still.
        if (!engineer_.focused()) move_head(unit, engineer_car_, elapsed, camera);
        else head_.started = false;
    } else {
        head_.started = false;
    }
    if (const auto door = engineer_.take_pass()) pass_to_next_car(*door);
    look_ = camera.forward();
}

// The switch the engineer on foot stands by (RTS 0x414D24): the nearest
// junction whose world object is within 5 m of his eye. In a network game or
// a scenario only hand switches (tsection's ManualJunctionShape, TrackShape
// flag 0x10), in a scenario only those no train's path holds; in a free run
// any.
std::optional<std::uint32_t> TrainView::junction_at_hand(const glm::vec3& eye) {
    if (!network_) return std::nullopt;
    if (!junction_spots_built_) {
        junction_spots_built_ = true;
        for (std::uint32_t n = 1; n < network_->node_count(); ++n) {
            const auto* node = network_->node(n);
            if (!node || node->kind != formats::TrackNodeKind::junction || node->branch_count() < 2) continue;
            if (const auto at = network_->node_position(n)) junction_spots_.emplace_back(n, *at);
        }
    }
    constexpr float reach = 5.0f;
    const bool hand_only = network_game_ || activity_ != nullptr;
    std::optional<std::uint32_t> best;
    float nearest = reach;
    for (const auto& [n, at] : junction_spots_) {
        const float distance = glm::length(local(at) - eye);
        if (distance > nearest) continue;
        const auto* node = network_->node(n);
        const auto* state = network_->junction(n);
        if (!node || !state) continue;
        if (hand_only && !(node->shape && node->shape->manual_junction)) continue;
        if (activity_ && !state->reservations.empty()) continue;
        nearest = distance;
        best = n;
    }
    return best;
}

// Enter by a switch (RTS 0x4121BC, object type 7): its next branch, round
// to the first. A network game asks the server (0x460A), whose answer is
// what stands.
void TrainView::throw_by_hand(const std::uint32_t node) {
    const auto* info = network_ ? network_->node(node) : nullptr;
    const auto* state = network_ ? network_->junction(node) : nullptr;
    if (!info || !state || info->branch_count() < 2) return;
    const auto next = static_cast<std::uint32_t>((state->selected + 1) % info->branch_count());
    if (network_game_) {
        junction_throws_.emplace_back(node, next);
        return;
    }
    if (!network_->throw_junction(node, next)) message_ = tr("The switch is occupied or held by a train's route.");
}

std::optional<TrainView::BoardTarget> TrainView::board_target(const glm::vec3& feet) {
    std::optional<BoardTarget> best;
    float nearest = 2.5f; // as the engineer's own get-on spots
    for (std::size_t u = 0; u < units_.size(); ++u) {
        const auto& unit = units_[u];
        // Another player's train: its cabs and vestibules too, on a server
        // with owners (stage 2: the server lets him in or not).
        const bool foreign = unit.remote && !(u == 0 && helping_);
        if ((foreign && !guest_boarding_) || unit.current.empty()) continue;
        // The driven train's cabs but the one he is at (its doors are the
        // engineer's own spots); his other trains' cabs.
        const bool driven = aboard(unit, u);
        if (!foreign && !driven && (u == 0 || !boardable_.contains(unit.train->id()))) continue;
        for (std::size_t i = 0; i < unit.cars.size(); ++i) {
            if (driven && i == engineer_car_) continue;
            const auto& car = unit.cars[i];
            if (!car.definition) continue;
            const auto* engine = car.definition->engine ? &*car.definition->engine : nullptr;
            if (!foreign && (!engine || engine->cabin.empty())) continue;
            const auto body = body_pose(unit, i, false);
            if (!body) continue;
            const glm::vec3 centre{body->transform[3]};
            if (std::hypot(centre.x - feet.x, centre.z - feet.z) > car.definition->length * 0.5f + 10.0f) continue;
            auto& cab = board_cabs_[car.key];
            if (!cab) {
                cab = make_cab(car, true);
                if (!cab) continue;
            }
            // A driving cab: a CabView, or a driver's chair in its Cabin (the
            // 2ЭС4К's sections have no CabView, testers 2026-11-12); a motor
            // car's Cabin that is its salon has neither.
            if (!foreign && !engine->cab_view && cab->description().chairs.empty()) continue;
            // Its doors as they are (the shape's nodes read: a door or a doorway).
            cab->poll();
            const auto to_scene = body->transform * cab->placement();
            for (const auto& [door, spot] : Engineer::get_on_points(*cab)) {
                const glm::vec3 at{to_scene * glm::vec4(spot, 1.0f)};
                const float d = std::hypot(at.x - feet.x, at.z - feet.z);
                if (d <= nearest) {
                    nearest = d;
                    best = BoardTarget{unit.train->id(), i, door};
                }
            }
        }
    }
    return best;
}

std::string TrainView::board(const std::uint64_t id, const std::size_t car, const bool seat) {
    if (console_) return "The dispatcher gets into no train.";
    if (is_player(id)) return {};
    const bool outside = engineer_.mode() == Engineer::Mode::outside;
    const auto feet = engineer_.feet();
    if (auto problem = set_role(id, Role::driven); !problem.empty()) return problem;
    // Into the engine he walked up to, when its DLL can take him there.
    if (car != SIZE_MAX && car != cab_car_ && !units_.empty() && car < units_.front().cars.size()) change_cab(car);
    if (seat || !outside) {
        if (cab_) set_engineer(true);
    } else {
        // Still on the ground at its door (attaching the cab let him go).
        visit_cab_.reset();
        engineer_car_ = cab_car_;
        engineer_.stand_outside(feet);
    }
    follow_train(id);
    std::cout << trf("the player takes train %s", units_.front().name.c_str()) << std::endl;
    return {};
}

void TrainView::set_walking(const bool on, const glm::vec3& eye) {
    visit_cab_.reset();
    visit_requested_ = false;
    engineer_car_ = cab_car_;
    hovered_.reset();
    if (!on) {
        engineer_.off();
        return;
    }
    glm::vec3 feet = eye;
    if (const auto ground = ground_height(feet)) {
        feet.y = *ground;
    } else {
        feet.y -= 1.7f;
    }
    engineer_.stand_outside(feet);
}

void TrainView::enter_cab() {
    set_engineer(true);
    const char* add = std::getenv("OPENRTS_CAB_LOOK_ADD");
    float yaw = 0.0f, pitch = 0.0f;
    if (!add || !cab_ || std::sscanf(add, "%f,%f", &yaw, &pitch) < 1) return;
    auto spot = engineer_.spot();
    spot.look_yaw += yaw;
    spot.look_pitch += pitch;
    engineer_.put(*cab_, spot);
}

void TrainView::set_engineer(const bool on) {
    visit_cab_.reset();
    visit_requested_ = false;
    if (on) follow_chosen_ = 0; // in a cab: F5 his train again
    engineer_car_ = cab_car_;
    hovered_.reset();
    if (on) {
        // By the first chair of the leading cab: a locomotive with a cab at
        // each end in one shape (the EP1M: chairs 0 and 1 at the rear, 2
        // and 3 at the front; its DLLs make the front cab the working one)
        // starts at the front, by the train's way (the car turned round in
        // the train, the cab shape turned in its car). With all chairs at
        // one end it is chair 0, as before. On foot by it, as RTS starts
        // him; Enter sits him down.
        std::size_t chair = 0;
        if (cab_ && !units_.empty() && cab_car_ < units_.front().cars.size()) {
            const auto& chairs = cab_->description().chairs;
            const float way = (units_.front().cars[cab_car_].flipped ? -1.0f : 1.0f) * (cab_->turned() ? -1.0f : 1.0f);
            for (std::size_t k = 1; k < chairs.size(); ++k) {
                if (chairs[k].position[2] * way > chairs[chair].position[2] * way + 0.5f) chair = k;
            }
        }
        if (cab_) {
            engineer_.stand_by(*cab_, chair);
        } else {
            engineer_.sit(chair);
        }
        put_at_desk_ = cab_ != nullptr;
    } else {
        engineer_.off();
        put_at_desk_ = false;
    }
}

namespace {

bool passage_door(const formats::CabDoor& door) {
    auto starts = [](const std::string& s) {
        return s.size() >= 5 && std::tolower(static_cast<unsigned char>(s[0])) == 'w' && std::tolower(static_cast<unsigned char>(s[1])) == 'a'
               && std::tolower(static_cast<unsigned char>(s[2])) == 'g' && std::tolower(static_cast<unsigned char>(s[3])) == 'o'
               && std::tolower(static_cast<unsigned char>(s[4])) == 'n';
    };
    return starts(door.from) || starts(door.to);
}

} // namespace

// RTS: InteriorDoor Connects ( MACHINE1 WAGON_BACK ) is the way into the car
// coupled at that end. The cab shape may be turned in its car (Cabin ( .. 1 ),
// VL10k section b), and the car in the train.
void TrainView::pass_to_next_car(const std::size_t door) {
    const auto* from = engineer_cab();
    if (!from || units_.empty() || door >= from->description().doors.size()) return;
    const auto& unit = units_.front();
    const std::size_t i = engineer_car_;
    if (i >= unit.cars.size()) return;
    const float z = (from->turned() ? -1.0f : 1.0f) * from->description().doors[door].position[2];
    // The car's +Z end looks to the front of the train unless the car is turned.
    const bool toward_front = (z > 0.0f) != unit.cars[i].flipped;
    if ((toward_front && i == 0) || (!toward_front && i + 1 >= unit.cars.size())) {
        message_ = tr("No car is coupled at that door.");
        return;
    }
    const std::size_t j = toward_front ? i - 1 : i + 1;
    // Car j's end that faces car i.
    const bool want_plus = toward_front ? unit.cars[j].flipped : !unit.cars[j].flipped;
    std::unique_ptr<CabView> created;
    CabView* to = nullptr;
    if (j == cab_car_) {
        to = cab_.get();
    } else if (const auto& car = unit.cars[j]; car.definition && CabView::has_room(*car.definition)) {
        created = take_cab(j);
        to = created.get();
    }
    if (!to) {
        message_ = tr("The next car has no interior to walk into.");
        return;
    }
    std::optional<std::size_t> arrival;
    float farthest = -1.0f;
    const auto& doors = to->description().doors;
    for (std::size_t k = 0; k < doors.size(); ++k) {
        if (!doors[k].has_position || !passage_door(doors[k])) continue;
        const float zk = (to->turned() ? -1.0f : 1.0f) * doors[k].position[2];
        if ((zk > 0.0f) != want_plus || std::abs(zk) <= farthest) continue;
        farthest = std::abs(zk);
        arrival = k;
    }
    if (!arrival) {
        keep_cab(j, std::move(created));
        message_ = tr("The next car has no door at this end.");
        return;
    }
    if (created) {
        keep_cab(i, std::move(visit_cab_));
        visit_cab_ = std::move(created);
        visit_requested_ = false;
    }
    // openRTS: straight through. Where he is against his door (beyond its
    // point towards the next car by so much, so far aside) he is against
    // the next car's door, as one walks through a gangway: 9 m from his
    // car's middle, 9 m from the next one's, not at its door's point
    // (RTS: the next car's door's way). His heading is kept.
    std::optional<glm::vec3> through;
    const auto from_body = body_pose(unit, i, false);
    const auto to_body = body_pose(unit, j, false);
    const auto& leaving = from->description().doors[door];
    const auto& entering = to->description().doors[*arrival];
    if (from_body && to_body && leaving.has_position && entering.has_position) {
        const glm::mat4 from_scene = from_body->transform * from->placement();
        const glm::mat4 to_scene = to_body->transform * to->placement();
        const glm::vec3 d{from_scene * glm::vec4{leaving.position[0], leaving.position[1], leaving.position[2], 1.0f}};
        const glm::vec3 a{to_scene * glm::vec4{entering.position[0], entering.position[1], entering.position[2], 1.0f}};
        const glm::vec3 feet{from_scene * glm::vec4{engineer_.feet(), 1.0f}};
        // Towards the next car, along the ground.
        glm::vec3 n = a - d;
        n.y = 0.0f;
        if (glm::length(n) > 1e-3f) {
            n = glm::normalize(n);
            const glm::vec3 v = feet - d;
            const float beyond = glm::dot(v, n);
            const glm::vec3 aside = v - n * beyond;
            // As far out of the next car's door, on its side of the gangway.
            glm::vec3 there = a - n * beyond + glm::vec3{aside.x, 0.0f, aside.z};
            there.y = feet.y;
            through = glm::vec3{glm::inverse(to_scene) * glm::vec4{there, 1.0f}};
        }
    }
    engineer_car_ = j;
    if (j == cab_car_) keep_cab(i, std::move(visit_cab_));
    to->poll();
    if (entering.can_be_opened) to->open_door(*arrival);
    // On the next car's floor there (its open door's plane, its planes), or
    // a step further in; else at its door's point as before.
    bool placed = false;
    if (through) {
        const glm::vec3 point{entering.position[0], through->y, entering.position[2]};
        glm::vec3 in = point - *through;
        in.y = 0.0f;
        const float length = glm::length(in);
        for (float s = 0.0f; s <= 1.0f && !placed; s += 0.1f) {
            const glm::vec3 at = length > 1e-4f ? *through + in / length * s : *through;
            if (!Engineer::cab_holds(*to, at, engineer_.height())) continue;
            engineer_.enter_cab(*to, *arrival, at);
            placed = true;
        }
    }
    if (!placed) engineer_.arrive(*to, *arrival);
    hovered_.reset();
    const auto feet_at = engineer_.feet();
    std::cout << (placed ? trf("the engineer goes through into car %zu straight on: at x %g z %g of its cab (its door's point x %g z %g)", j + 1,
                               static_cast<double>(feet_at.x), static_cast<double>(feet_at.z), static_cast<double>(entering.position[0]),
                               static_cast<double>(entering.position[2]))
                         : trf("the engineer goes through into car %zu at its door: at x %g z %g of its cab (its door's point x %g z %g)", j + 1,
                               static_cast<double>(feet_at.x), static_cast<double>(feet_at.z), static_cast<double>(entering.position[0]),
                               static_cast<double>(entering.position[2])))
              << std::endl;
    // Into another engine's cab with a desk: RTS makes it the player's at
    // once (0x435654 -> 0x436734 -> 0x468C74: Init, ChangeLoco, the groups).
    if (j != cab_car_ && !to->description().switches.empty()) change_cab(j);
}

void TrainView::keep_cab(const std::size_t car, std::unique_ptr<CabView> cab) {
    if (!cab || units_.empty() || car >= units_.front().cars.size()) return;
    board_cabs_[units_.front().cars[car].key] = std::move(cab);
}

std::unique_ptr<CabView> TrainView::take_cab(const std::size_t car) {
    if (units_.empty() || car >= units_.front().cars.size()) return nullptr;
    const auto& c = units_.front().cars[car];
    if (!c.definition) return nullptr;
    if (const auto it = board_cabs_.find(c.key); it != board_cabs_.end() && it->second) {
        auto cab = std::move(it->second);
        board_cabs_.erase(it);
        return cab;
    }
    return make_cab(c);
}

void TrainView::stand_at_hand_switch() {
    if (!network_ || !loaded()) return;
    const auto body = body_pose(units_.front(), 0, false);
    if (!body) return;
    (void)junction_at_hand(glm::vec3{0.0f}); // the junctions' places
    const glm::vec3 head{body->transform[3]};
    const simulation::TrackPoint* spot = nullptr;
    float nearest = std::numeric_limits<float>::max();
    for (const auto& [n, at] : junction_spots_) {
        const auto* node = network_->node(n);
        if (!node || !node->shape || !node->shape->manual_junction) continue;
        const float d = glm::length(local(at) - head);
        if (d < nearest) {
            nearest = d;
            test_hand_switch_ = n;
            spot = &at;
        }
    }
    if (!spot) {
        std::cout << "test: no hand switch on the route" << std::endl;
        return;
    }
    const glm::vec3 side{std::cos(spot->heading), 0.0f, -std::sin(spot->heading)};
    set_walking(true, local(*spot) + side * 2.5f + glm::vec3{0.0f, 1.7f, 0.0f});
    const auto* node = network_->node(test_hand_switch_);
    std::cout << "test: on foot by hand switch " << test_hand_switch_ << " (" << node->shape->file_name << ", " << nearest
              << " m from the first car), branch " << network_->junction(test_hand_switch_)->selected << std::endl;
}

bool TrainView::click_display(const std::string& display, const float x, const float y) {
#ifdef OPENRTS_HAS_RMLUI
    if (!displays_ || units_.empty() || engineer_car_ >= units_.front().cars.size()) return false;
    const bool clicked = displays_->click(units_.front().cars[engineer_car_].key, display, x, y);
    std::cout << (clicked ? trf("the engineer clicks the display '%s' at %.0f, %.0f with the mouse", display.c_str(), x, y)
                          : trf("displays: no display '%s' in the cab", display.c_str()))
              << std::endl;
    return clicked;
#else
    (void)display;
    (void)x;
    (void)y;
    return false;
#endif
}

void TrainView::click_screen(const std::uint32_t display, const std::size_t object) {
    if (!legacy_) return;
    legacy_->click_screen(display, object);
    std::cout << trf("the engineer clicks object %zu of the screen %u with the mouse (as asked)", object, display) << std::endl;
}

void TrainView::report_hand_switch() const {
    const auto* state = network_ && test_hand_switch_ ? network_->junction(test_hand_switch_) : nullptr;
    if (!state) return;
    std::cout << "test: hand switch " << test_hand_switch_ << " branch " << state->selected << ", prompt \"" << board_prompt_ << "\""
              << std::endl;
}

void TrainView::stand_at_cab_door(const std::size_t car) {
    if (!loaded() || units_.front().role != Role::driven || car >= units_.front().cars.size()) return;
    const auto& unit = units_.front();
    const auto& c = unit.cars[car];
    if (!c.definition || !CabView::has_room(*c.definition)) return;
    auto& cab = board_cabs_[c.key];
    if (!cab) cab = make_cab(c);
    const auto body = body_pose(unit, car, false);
    if (!cab || !body) return;
    const auto points = Engineer::get_on_points(*cab);
    if (points.empty()) return;
    // A passenger door (the driver opens it): opened for the test.
    if (const auto door = points.front().first; door < cab->description().doors.size() && !cab->description().doors[door].can_be_opened)
        cab->open_door(door);
    const glm::vec3 at{body->transform * cab->placement() * glm::vec4(points.front().second, 1.0f)};
    const auto mode = engineer_.mode();
    std::cout << "test: the engineer was " << (mode == Engineer::Mode::outside ? "outside" : mode == Engineer::Mode::seated ? "seated" : engineer_.inside() ? "inside" : "off")
              << " in car " << engineer_car_ + 1 << ", the cab of car " << cab_car_ + 1 << " driven; outer doors open:";
    for (std::size_t i = 0; i < unit.cars.size(); ++i) {
        std::size_t open = 0;
        for (const auto& door : doors_of(unit.cars[i]).doors) open += door.open > 0.5f ? 1 : 0;
        std::cout << " car " << i + 1 << " " << open;
    }
    // Each DLL car's switches as its DLL holds them.
    for (std::size_t i = 0; legacy_ && i < unit.cars.size(); ++i) {
        const auto* out = legacy_->output(i);
        if (!out || out->switches.empty()) continue;
        std::cout << "; car " << i + 1 << " switches";
        for (std::size_t k = 0; k < out->switches.size() && k < 12; ++k) std::cout << ' ' << out->switches[k].state;
    }
    std::cout << std::endl;
    // A passenger car's salon: it becomes his room's car, as walking up to it
    // (its door opened again: the cab taken is the same).
    const auto door = points.front().first;
    const glm::mat4 placement = cab->placement();
    const auto d = cab->description().doors[door];
    if (!c.definition->engine) {
        // The train's passenger doors of the car open, as the driver opens them.
        doors_of(units_.front().cars[car]).groups_open = 0xFFu;
        if (auto* taken = take_engineer_cab(car); taken && !d.can_be_opened) taken->open_door(door);
    }
    engineer_.stand_outside(at);
    // Facing the door.
    if (d.has_position) {
        const glm::vec3 door_at{body->transform * placement * glm::vec4(d.position[0], d.position[1], d.position[2], 1.0f)};
        const glm::vec3 eye = at + glm::vec3{0.0f, engineer_.eye_height(), 0.0f};
        if (glm::length(door_at - eye) > 1e-3f) look_once_ = glm::normalize(door_at - eye);
    }
    std::cout << "test: on foot at the door of the cab of car " << car + 1 << std::endl;
}

CabView* TrainView::take_engineer_cab(const std::size_t car) {
    if (units_.empty() || car >= units_.front().cars.size()) return nullptr;
    if (car == cab_car_) {
        keep_cab(engineer_car_, std::move(visit_cab_));
    } else if (car != engineer_car_ || !visit_cab_) {
        auto taken = take_cab(car);
        if (!taken) return nullptr;
        keep_cab(engineer_car_, std::move(visit_cab_));
        visit_cab_ = std::move(taken);
        visit_requested_ = false;
    }
    engineer_car_ = car;
    // A cab with a desk is driven from at once, as when he walks into it
    // (pass_to_next_car; RTS 0x435654 -> 0x468C74).
    if (car != cab_car_ && visit_cab_ && !visit_cab_->description().switches.empty()) change_cab(car);
    return engineer_cab();
}

void TrainView::stand_at_passage(const std::size_t car) {
    if (!loaded() || units_.empty() || car >= units_.front().cars.size()) return;
    auto& unit = units_.front();
    CabView* cab = take_engineer_cab(car);
    if (!cab) {
        std::cout << "test: car " << car + 1 << " has no cab or salon" << std::endl;
        return;
    }
    cab->poll();
    // Its passage door towards the train's rear when a car is there, else the front.
    const auto& doors = cab->description().doors;
    std::optional<std::size_t> pick;
    for (std::size_t k = 0; k < doors.size(); ++k) {
        if (!passage_door(doors[k]) || !doors[k].has_position || doors[k].parent >= 0) continue;
        const bool toward_front = ((cab->turned() ? -1.0f : 1.0f) * doors[k].position[2] > 0.0f) != unit.cars[car].flipped;
        const bool coupled = toward_front ? car > 0 : car + 1 < unit.cars.size();
        if (!coupled) continue;
        if (!pick || !toward_front) pick = k;
    }
    if (!pick) {
        std::cout << "test: car " << car + 1 << " has no passage door to a coupled car" << std::endl;
        return;
    }
    cab->open_door(*pick);
    engineer_.arrive(*cab, *pick);
    hovered_.reset();
    // Looking at the door (the next car's room is drawn only so).
    if (const auto body = body_pose(unit, car, false)) {
        const glm::vec3 door{doors[*pick].position[0], doors[*pick].position[1], doors[*pick].position[2]};
        const glm::vec3 eye = engineer_.feet() + glm::vec3{0.0f, engineer_.eye_height(), 0.0f};
        look_once_ = glm::vec3{body->transform * cab->placement() * glm::vec4{door - eye, 0.0f}};
    }
    std::cout << "test: on foot in car " << car + 1 << " at its door " << doors[*pick].name << std::endl;
}

void TrainView::walk_up_to_cab(const std::size_t car, const glm::vec3& feet) {
    if (!take_engineer_cab(car)) return;
    engineer_.stand_outside(feet);
    std::cout << trf("the player goes to the cab of car %zu", car + 1) << std::endl;
}

std::optional<std::pair<std::size_t, std::size_t>> TrainView::find_car(const std::uint32_t key) const {
    for (std::size_t u = 0; u < units_.size(); ++u)
        for (std::size_t i = 0; i < units_[u].cars.size(); ++i)
            if (units_[u].cars[i].key == key) return std::pair{u, i};
    return std::nullopt;
}

CabView* TrainView::car_cab(const std::size_t u, const std::size_t i, const bool create) {
    if (u >= units_.size() || i >= units_[u].cars.size()) return nullptr;
    if (u == 0 && i == cab_car_ && cab_) return cab_.get();
    if (u == 0 && i == engineer_car_ && visit_cab_) return visit_cab_.get();
    const auto& car = units_[u].cars[i];
    if (const auto it = board_cabs_.find(car.key); it != board_cabs_.end() && it->second) return it->second.get();
    // A Cabin: a driving cab or a motor car's salon (the ED9M's); a
    // passenger car's Interior: its salon.
    if (!create || !car.definition || !CabView::has_room(*car.definition)) return nullptr;
    auto cab = make_cab(car);
    if (!cab) return nullptr;
    auto* raw = cab.get();
    board_cabs_[car.key] = std::move(cab);
    return raw;
}

std::optional<CarOutside> TrainView::car_outside(const std::size_t u, const std::size_t i, const bool with_cab) {
    if (u >= units_.size()) return std::nullopt;
    auto& unit = units_[u];
    if (i >= unit.cars.size() || !unit.cars[i].outside || unit.current.empty()) return std::nullopt;
    const auto body = body_pose(unit, i, false);
    if (!body) return std::nullopt;
    auto& car = unit.cars[i];
    CarOutside out;
    out.details = car.outside.get();
    out.transform = body->transform;
    out.width = car.definition && car.definition->width > 1.0f ? car.definition->width : 3.1f;
    const auto* details = car.outside.get();
    // The car's doors live as long as the car (its CarId's components).
    const auto* doors = &doors_of(car);
    out.door_open = [details, doors](std::size_t k) {
        // A leaf has its door's state (ParentObject).
        for (int guard = 0; k < details->door_details.size() && details->door_details[k].parent >= 0 && guard < 8; ++guard)
            k = static_cast<std::size_t>(details->door_details[k].parent);
        if (const auto* door = doors->at_index(k)) return door->open >= 0.6f;
        return true; // no node of its own: a doorway
    };
    if (with_cab) {
        if (const CabView* cab = car_cab(u, i, true)) {
            out.cab_holds = [cab, height = engineer_.height()](const glm::vec3& at_car) {
                return Engineer::cab_holds(*cab, glm::vec3{glm::inverse(cab->placement()) * glm::vec4{at_car, 1.0f}}, height);
            };
        }
    }
    return out;
}

std::optional<TrainView::LadderTarget> TrainView::ladder_target(const glm::vec3& eye, const glm::vec3& forward) {
    std::optional<LadderTarget> best;
    for (std::size_t u = 0; u < units_.size(); ++u) {
        const auto& unit = units_[u];
        if (unit.remote || unit.current.empty()) continue;
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size(); ++i) {
            const auto& car = unit.cars[i];
            if (!car.outside || car.outside->ladders.empty() || !car.definition) continue;
            const auto here = local(unit.current[i].front);
            if (glm::distance(glm::vec2{here.x, here.z}, glm::vec2{eye.x, eye.z}) > car.definition->length + 8.0f) continue;
            const auto outside = car_outside(u, i, false);
            if (!outside) continue;
            if (const auto ladder = Engineer::ladder_in_reach(*outside, eye, forward); ladder && (!best || ladder->second < best->distance))
                best = LadderTarget{u, i, ladder->first, ladder->second};
        }
    }
    return best;
}

void TrainView::carry_out(const Engineer::Event& event) {
    using Kind = Engineer::Event::Kind;
    if (event.kind == Kind::none) return;
    if (event.kind == Kind::onto_car) {
        // Out of his cab onto its car's outside (RTS 0x431E00 / 0x431270).
        auto* cab = engineer_cab();
        if (!cab || units_.empty() || engineer_car_ >= units_.front().cars.size()) return;
        const std::size_t i = engineer_car_;
        const auto outside = car_outside(0, i);
        if (!outside) return;
        const glm::vec3 at_car{cab->placement() * glm::vec4{event.at, 1.0f}};
        std::optional<std::size_t> path;
        if (event.by_path) {
            if (event.door >= cab->description().doors.size()) return;
            const auto name = lower(cab->description().doors[event.door].name);
            for (std::size_t k = 0; k < outside->details->door_details.size(); ++k) {
                const auto& door = outside->details->door_details[k];
                if (lower(door.name) == name && !door.trajectory.empty()) path = k;
            }
            if (!path) return; // RTS: only a door with a way (flag 1)
        } else if (outside_footing(*outside->details, outside->door_open, at_car).kind == OutsideFooting::Kind::none) {
            return; // not onto anything there: he stays
        }
        // Where the way ends: the cab door's other side (RTS 0x431270), the
        // car's walkway or (EXTERIOR) the ground at the steps' foot.
        std::string end = "ext_wag";
        if (event.by_path && event.door < cab->description().doors.size()) {
            const auto& door = cab->description().doors[event.door];
            if (!passage_door(door) && (lower(door.from) == "exterior" || lower(door.to) == "exterior")) end = "exterior";
        }
        if (end == "exterior") std::cout << trf("the engineer climbs down from car %zu", i + 1) << std::endl;
        engineer_.step_onto_car(*outside, at_car, path, end);
        outside_car_ = units_.front().cars[i].key;
        // The cab he left stays with its doors.
        if (engineer_car_ != cab_car_) keep_cab(engineer_car_, std::move(visit_cab_));
        engineer_car_ = cab_car_;
        hovered_.reset();
        std::cout << trf("the engineer goes out onto car %zu", i + 1) << std::endl;
        return;
    }
    if (event.kind == Kind::climb_in) {
        // On the ground at his cab's door: up the car's way of its name.
        auto* cab = engineer_cab();
        if (!cab || units_.empty() || engineer_car_ >= units_.front().cars.size() || event.door >= cab->description().doors.size())
            return;
        const std::size_t i = engineer_car_;
        const auto outside = car_outside(0, i);
        if (!outside) return;
        const auto& doors = outside->details->door_details;
        const auto& cab_door = cab->description().doors[event.door];
        const auto name = lower(cab_door.name);
        // The car's door of that name with a way; a leaf without one (a
        // coach's DOOR_B, ParentObject ( 0 )) by its parent's; no door of
        // that name (a salon borrowed from another car, its doors named
        // otherwise): the car's door with a way nearest the salon's.
        std::optional<std::size_t> way;
        for (std::size_t k = 0; k < doors.size() && !way; ++k) {
            if (lower(doors[k].name) != name) continue;
            if (!doors[k].trajectory.empty()) way = k;
            else if (doors[k].parent >= 0 && static_cast<std::size_t>(doors[k].parent) < doors.size()
                     && !doors[static_cast<std::size_t>(doors[k].parent)].trajectory.empty())
                way = static_cast<std::size_t>(doors[k].parent);
        }
        if (!way && cab_door.has_position) {
            const glm::vec3 at{cab_door.position[0], cab_door.position[1], cab_door.position[2]};
            float best = 1e30f;
            for (std::size_t k = 0; k < doors.size(); ++k) {
                if (doors[k].trajectory.empty() || !doors[k].has_position) continue;
                const float d = glm::distance(at, glm::vec3{doors[k].position[0], doors[k].position[1], doors[k].position[2]});
                if (d < best) {
                    best = d;
                    way = k;
                }
            }
        }
        if (!way) return;
        engineer_.go_through(*outside, *way);
        outside_car_ = units_.front().cars[i].key;
        hovered_.reset();
        std::cout << trf("the engineer climbs up into car %zu by its door %s", i + 1, doors[*way].name.c_str()) << std::endl;
        return;
    }
    const auto at = outside_car_ ? find_car(*outside_car_) : std::nullopt;
    if (!at) return;
    auto [u, i] = *at;
    auto& car = units_[u].cars[i];
    if (!car.outside) return;
    switch (event.kind) {
    case Kind::outer_door:
        work_outer_door(u, i, event.door);
        return;
    case Kind::into_cab: {
        if (event.door >= car.outside->door_details.size()) return;
        const auto name = lower(car.outside->door_details[event.door].name);
        const auto key = car.key;
        if (u != 0 || (units_[u].role != Role::driven && !helping_)) {
            // Another train's engine: his own other train becomes the driven one.
            const auto id = units_[u].train->id();
            std::string problem = boardable_.contains(id) ? set_role(id, Role::driven) : std::string("This is not your train.");
            if (problem.empty()) {
                const auto again = find_car(key);
                if (!again || again->first != 0) problem = "This is not your train.";
                if (again) std::tie(u, i) = *again;
            }
            if (!problem.empty()) {
                message_ = tr(problem.c_str());
                if (auto outside = car_outside(u, i)) engineer_.step_onto_car(*outside, event.at);
                return;
            }
        }
        CabView* cab = take_engineer_cab(i);
        if (!cab) {
            message_ = tr("The next car has no interior to walk into.");
            return;
        }
        std::size_t door = 0;
        const auto& doors = cab->description().doors;
        for (std::size_t j = 0; j < doors.size(); ++j)
            if (lower(doors[j].name) == name) door = j;
        engineer_.enter_cab(*cab, door, glm::vec3{glm::inverse(cab->placement()) * glm::vec4{event.at, 1.0f}});
        outside_car_.reset();
        hovered_.reset();
        std::cout << trf("the engineer goes into the cab of car %zu", i + 1) << std::endl;
        return;
    }
    case Kind::next_car: {
        auto& unit = units_[u];
        const auto from = car_outside(u, i, false);
        if (!from) return;
        // The car's +Z end looks to the front of the train unless it is turned.
        const bool toward_front = (event.side > 0) != unit.cars[i].flipped;
        if (!((toward_front && i == 0) || (!toward_front && i + 1 >= unit.cars.size()))) {
            const std::size_t j = toward_front ? i - 1 : i + 1;
            if (const auto to = car_outside(u, j, false)) {
                const glm::vec3 scene{from->transform * glm::vec4{event.at, 1.0f}};
                const glm::vec3 there{glm::inverse(to->transform) * glm::vec4{scene, 1.0f}};
                if (const auto held = outside_footing(*to->details, to->door_open, there); held.kind != OutsideFooting::Kind::none) {
                    engineer_.step_onto_car(*to, held.at);
                    outside_car_ = unit.cars[j].key;
                    return;
                }
            }
        }
        if (event.or_off) engineer_.get_off_car(*from, event.at);
        return;
    }
    default:
        return;
    }
}

void TrainView::work_outer_door(const std::size_t u, const std::size_t i, const std::size_t k) {
    if (u >= units_.size() || i >= units_[u].cars.size()) return;
    auto& car = units_[u].cars[i];
    if (!car.outside || k >= car.outside->door_details.size()) return;
    const auto name = lower(car.outside->door_details[k].name);
    // A cab's door: the cab's of the same name (the outer one follows it).
    if (auto* cab = car_cab(u, i, true)) {
        const auto& doors = cab->description().doors;
        for (std::size_t j = 0; j < doors.size(); ++j) {
            if (lower(doors[j].name) != name) continue;
            cab->toggle_door(j);
            return;
        }
    }
    if (auto* door = doors_of(car).at_index(k)) door->wanted = !(door->open >= 0.6f);
}

const TrainView::CarMeshData* TrainView::car_mesh(const core::VirtualPath& shape) {
    const std::string key(shape.str());
    auto it = car_meshes_.find(key);
    if (it == car_meshes_.end()) {
        CarMesh entry;
        try {
            entry.loading = std::async(std::launch::async, [vfs = vfs_, shape]() -> std::shared_ptr<const CarMeshData> {
                try {
                    const core::LoadSlot load_slot; // the loading threads' budget
                    auto model = assets::load_msts_shape(*vfs, shape).model;
                    if (!model.ok()) return nullptr;
                    auto data = std::make_shared<CarMeshData>();
                    data->mesh = CabCollision::build(model);
                    model.vertices.clear();
                    model.vertices.shrink_to_fit();
                    model.indices.clear();
                    model.indices.shrink_to_fit();
                    data->rig = std::move(model);
                    return data;
                } catch (const std::exception& error) {
                    std::cout << "car mesh " << shape.str() << ": " << error.what() << std::endl;
                    return nullptr;
                } catch (...) {
                    std::cout << "car mesh " << shape.str() << ": unknown error" << std::endl;
                    return nullptr;
                }
            });
        } catch (...) {
            entry.loading = {};
        }
        car_meshes_.emplace(key, std::move(entry));
        return nullptr;
    }
    auto& entry = it->second;
    if (entry.loading.valid()) {
        if (entry.loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
        entry.data = core::guarded_job([&] { return entry.loading.get(); }, [](const std::string&) { return std::shared_ptr<const CarMeshData>(); });
    }
    return entry.data && !entry.data->mesh.empty() ? entry.data.get() : nullptr;
}

void TrainView::outer_door_pointer(const glm::vec3& eye, const glm::vec3& direction, const bool click) {
    constexpr float reach = 3.0f;
    struct Best {
        std::size_t u{}, i{}, k{};
        float distance{};
    };
    std::optional<Best> best;
    float nearest = reach;
    for (std::size_t u = 0; u < units_.size(); ++u) {
        const auto& unit = units_[u];
        if (unit.remote || unit.current.empty()) continue;
        for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size(); ++i) {
            const auto& car = unit.cars[i];
            const auto& car_doors = doors_of(car).doors;
            if (car_doors.empty() || !car.outside || !car.definition) continue;
            const auto body = body_pose(unit, i, false);
            if (!body) continue;
            const float length = car.definition->length > 1.0f ? car.definition->length : 20.0f;
            if (glm::distance(glm::vec3{body->transform[3]}, eye) > length * 0.5f + reach + 3.0f) continue;
            const auto* data = car_mesh(car.shape);
            if (!data) continue;
            const auto& rig = data->rig;
            const glm::mat4 to_car = glm::inverse(body->transform);
            const glm::vec3 o{to_car * glm::vec4{eye, 1.0f}};
            const glm::vec3 d = glm::normalize(glm::vec3{to_car * glm::vec4{direction, 0.0f}});
            // Each door's node and the nodes below it.
            const auto nodes_of = [&](const std::int32_t node) {
                std::vector<std::int32_t> nodes{node};
                for (bool grew = true; grew;) {
                    grew = false;
                    for (std::size_t n = 0; n < rig.parents.size(); ++n) {
                        const auto parent = rig.parents[n];
                        if (parent < 0 || std::find(nodes.begin(), nodes.end(), parent) == nodes.end()) continue;
                        if (std::find(nodes.begin(), nodes.end(), static_cast<std::int32_t>(n)) != nodes.end()) continue;
                        nodes.push_back(static_cast<std::int32_t>(n));
                        grew = true;
                    }
                }
                return nodes;
            };
            std::vector<std::vector<std::int32_t>> door_nodes;
            std::vector<std::uint8_t> skip(rig.nodes.size(), 0);
            for (std::size_t a = 0; a < car_doors.size() && a < car.door_nodes.size(); ++a) {
                const auto& drawn = car.door_nodes[a];
                door_nodes.push_back(drawn.node >= 0 ? nodes_of(drawn.node) : std::vector<std::int32_t>{});
                // An open door is tried where it is drawn, below.
                if (car_doors[a].open >= 0.6f && drawn.last_frame > 0.0f)
                    for (const auto n : door_nodes.back())
                        if (static_cast<std::size_t>(n) < skip.size()) skip[static_cast<std::size_t>(n)] = 1;
            }
            const auto rest = data->mesh.ray(o, d, nearest, skip);
            float limit = rest ? rest->distance : nearest;
            std::optional<std::size_t> hit_door;
            if (rest && rest->node >= 0) {
                for (std::size_t a = 0; a < door_nodes.size() && !hit_door; ++a)
                    if (std::find(door_nodes[a].begin(), door_nodes[a].end(), rest->node) != door_nodes[a].end()) hit_door = a;
            }
            for (std::size_t a = 0; a < door_nodes.size(); ++a) {
                const auto& door = car_doors[a];
                const auto& drawn = car.door_nodes[a];
                if (drawn.node < 0 || drawn.last_frame <= 0.0f || door.open < 0.6f) continue;
                if (const auto hit = data->mesh.ray_posed(rig, drawn.node, door.open * drawn.last_frame, door_nodes[a], o, d, limit)) {
                    limit = hit->distance;
                    hit_door = a;
                }
            }
            if (rest || hit_door) nearest = (std::min)(nearest, limit); // a nearer car body hides what is behind it
            if (!hit_door) {
                if (rest && best && rest->distance < best->distance) best.reset();
                continue;
            }
            best = Best{u, i, car_doors[*hit_door].index, limit};
        }
    }
    if (!best) return;
    const auto& car = units_[best->u].cars[best->i];
    const auto& details = car.outside->door_details;
    // A leaf (ParentObject) is worked through the door it follows.
    std::size_t k = best->k;
    for (int guard = 0; k < details.size() && details[k].parent >= 0 && guard < 8; ++guard) k = static_cast<std::size_t>(details[k].parent);
    if (k >= details.size()) return;
    const auto* hovered = doors_of(car).at_index(k);
    const bool open = hovered && hovered->open >= 0.6f;
    const bool by_hand = details[k].can_be_opened;
    door_hover_ = DoorHover{.at = eye + direction * best->distance,
                            .text = !by_hand ? tr("The passenger doors are opened from the driver's cab.")
                                    : open   ? tr("Door: click to close")
                                             : tr("Door: click to open")};
    if (click && by_hand) {
        work_outer_door(best->u, best->i, k);
        std::cout << (open ? trf("the engineer shuts door %s of car %zu with the mouse", details[k].name.c_str(), best->i + 1)
                           : trf("the engineer opens door %s of car %zu with the mouse", details[k].name.c_str(), best->i + 1))
                  << std::endl;
    }
}

std::string TrainView::set_live(const std::uint64_t id, const bool live) {
    auto* unit = find_unit(id);
    if (!unit) return "no such train";
    if (unit->remote) return "another player drives this train";
    if (unit == &units_.front()) return {};
    if (live && unit->role == Role::ai) {
        unit->role = Role::standing;
        attach_role(*unit);
    }
    unit->live = live;
    unit->train->set_asleep(!live && unit->role == Role::standing);
    if (!legacy_) return live ? std::string{} : std::string{};
    const bool had = unit->host;
    unit->host = live;
    if (had != live && !reconsist_host()) {
        if (auto* again = find_unit(id)) again->host = had, again->live = had;
        reconsist_host();
        return "its DLLs could not be started";
    }
    return {};
}

std::uint64_t TrainView::last_train_id() const { return units_.empty() ? 0 : units_.back().train->id(); }

std::optional<simulation::TrackLocation> TrainView::ahead_of_player(const double length, const double gap) const {
    if (!placed()) return std::nullopt;
    auto front = driven().front_end();
    if (!front) return std::nullopt;
    front->move(length + gap);
    return simulation::TrackLocation{.node = front->node(), .offset = front->offset(), .forward = front->forward()};
}

std::optional<glm::vec3> TrainView::cab_switch_point(const std::uint32_t id) const {
    const auto* cab = engineer_cab();
    if (!cab || units_.empty() || engineer_car_ >= units_.front().cars.size()) return std::nullopt;
    const auto body = body_pose(units_.front(), engineer_car_, false);
    if (!body) return std::nullopt;
    const glm::mat4 to_scene = cab_to_scene_ ? *cab_to_scene_ : body->transform * cab->placement();
    const auto& all = cab->description().switches;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].id != id) continue;
        const auto at = cab->control_point(i); // its node, else its Position
        if (!at) return std::nullopt;
        return glm::vec3{to_scene * glm::vec4{*at, 1.0f}};
    }
    return std::nullopt;
}

void TrainView::pointer(const glm::vec3& eye, const std::optional<glm::vec3>& direction, const bool click, const bool shift,
                        const float scroll, const bool release, const glm::vec2& cursor, const bool held) {
    mouse_down_ = held;
#ifdef OPENRTS_HAS_RMLUI
    // The button let go after a press on a display's button: to its
    // document, wherever the mouse is now (a quick click: below, after the press).
    if (release && !click && display_pressed_) {
        display_pressed_ = false;
        if (displays_) displays_->release();
    }
#endif
    // A helper's hands work the engineer's cab (helper_cab_), else the DLLs here.
    LegacyCab* hands = helping_ ? helper_cab_.get() : legacy_.get();
    // A control in hand (RTS 0x4121BC) follows the cursor while the button
    // is down; the rest of the cab waits.
    if (hands && hands->dragging()) {
        if (!held || release) {
            hands->drag_end();
        } else {
            hands->drag(cursor.x - drag_cursor_.x, cursor.y - drag_cursor_.y, shift);
            drag_cursor_ = cursor;
        }
        if (hands->dragging()) return;
    }
    // A press and its let-go in one frame (a quick click, a slow frame): the
    // press first, the let-go after it, whichever way this returns (let go
    // first, the button pressed after stayed down: testers 2026-12-05, the
    // horn blowing on).
    struct LetGoAfter {
        LegacyCab* hands;
        bool on;
        ~LetGoAfter() {
            if (on && hands) hands->release();
        }
    } let_go_after{hands, release && click};
    if (release && hands && !click) hands->release();
    hovered_.reset();
    door_hover_.reset();
    // On foot by the train: the cars' outer doors under the mouse.
    if (direction && car_view_ == CarView::off && !engineer_.passing()
        && (engineer_.mode() == Engineer::Mode::outside || engineer_.mode() == Engineer::Mode::on_car)) {
        outer_door_pointer(eye, *direction, click);
        return;
    }
    const auto* cab = engineer_cab();
#ifdef OPENRTS_HAS_RMLUI
    // Off the cab: off its displays too.
    struct DisplaysLeft {
        TrainDisplays* displays;
        bool on = true;
        ~DisplaysLeft() {
            if (on && displays) displays->hover(std::nullopt);
        }
    } displays_left{displays_};
#endif
    if (!direction || !viewing_inside() || !cab || units_.empty() || engineer_car_ >= units_.front().cars.size()) return;
    const auto body = body_pose(units_.front(), engineer_car_, false);
    if (!body) return;
    const glm::mat4 to_scene = cab_to_scene_ ? *cab_to_scene_ : body->transform * cab->placement();
    const glm::mat4 to_cab = glm::inverse(to_scene);
    const glm::vec3 origin{to_cab * glm::vec4{eye, 1.0f}};
    const glm::vec3 along = glm::normalize(glm::vec3{to_cab * glm::vec4{*direction, 0.0f}});
    // The reach is each control's Radius (RTS); the ray goes as far as any.
    hovered_ = cab->pick(origin, along, 4.0f);
    // A door under the mouse, nearer than any control (openRTS: a click
    // opens or shuts it; RTS works doors with Enter only).
    if (const auto door = cab->pick_door(origin, along, 2.5f); door && (!hovered_ || door->distance < hovered_->distance)) {
        hovered_.reset();
        const auto root = cab->door_root(door->door);
        const auto& doors = cab->description().doors;
        const bool by_hand = root < doors.size() && doors[root].can_be_opened;
        const bool open = cab->door_open(root);
        door_hover_ = DoorHover{.at = glm::vec3{to_scene * glm::vec4{origin + along * door->distance, 1.0f}},
                                .text = !by_hand ? tr("The passenger doors are opened from the driver's cab.")
                                        : open   ? tr("Door: click to close")
                                                 : tr("Door: click to open")};
        if (click && by_hand) {
            if (CabView* own = engineer_car_ == cab_car_ ? cab_.get() : visit_cab_.get()) {
                own->toggle_door(root);
                std::cout << (open ? trf("the engineer shuts the cab's door %s with the mouse", doors[root].name.c_str())
                                   : trf("the engineer opens the cab's door %s with the mouse", doors[root].name.c_str()))
                          << std::endl;
            }
            return;
        }
    }
#ifdef OPENRTS_HAS_RMLUI
    // A train display's button under the mouse (an element with
    // data-event-click), nearer than any control: the player's click goes to
    // its document, the event it raises to the car's DLL
    // (OpenRTS_NextDisplayEvent; docs/train-displays.md, "Buttons").
    if (displays_ && !door_hover_) {
        auto hit = displays_->pick(units_.front().cars[engineer_car_].key, cab->shape_file(), origin, along, 4.0f);
        if (hit && hovered_ && hovered_->distance + 0.01f < hit->distance) hit.reset();
        displays_left.on = false;
        if (displays_->hover(hit) && hit) {
            hovered_.reset();
            if (click) {
                displays_->press();
                display_pressed_ = true;
                std::cout << trf("the engineer clicks the display '%s' at %.0f, %.0f with the mouse", hit->display.c_str(), hit->x, hit->y)
                          << std::endl;
                if (release) {
                    displays_->release();
                    display_pressed_ = false;
                }
            }
            return;
        }
    }
#endif
    // A chair under the mouse while he stands: a click sits him down.
    if (engineer_.mode() == Engineer::Mode::standing && !hovered_ && !door_hover_) {
        if (const auto chair = cab->pick_chair(origin, along, 3.0f)) {
            const auto& position = cab->description().chairs[chair->chair].position;
            door_hover_ = DoorHover{.at = glm::vec3{to_scene * glm::vec4{position[0], position[1] + 0.15f, position[2], 1.0f}},
                                    .text = tr("Chair: click to sit down")};
            if (click) {
                engineer_.sit_down(*cab, chair->chair);
                return;
            }
        }
    }
    // The wheel on a screen of the cab (TME's InsideThreeDimCamera): the eye
    // up close to read it, then back - the wheel down lets it go, and so does
    // * (restore_screen_focus). A switch in front of the screen keeps the
    // wheel: it turns the handle below.
    if (engineer_.focused()) {
        if (scroll != 0.0f) {
            if (scroll < 0.0f) engineer_.release_focus();
            return;
        }
    } else if (scroll > 0.0f && engineer_.inside() && !helping_ && !(hovered_ && hovered_->control)) {
        if (const auto screen = cab->pick_screen(origin, along, 4.0f)) {
            if (const auto focus = cab_screen_focus(screen->plane, origin, frame_fov_, frame_aspect_)) {
                engineer_.focus_screen(focus->eye, focus->forward);
                hovered_.reset();
                return;
            }
        }
    }
    // A screen's sub-object under the mouse, nearer than any control: a click
    // works it (RTS 0x4121BC -> 0x43823C), on a screen the DLL keeps dark too
    // (the ЧМЭ3эко's monitor comes on with its «ВКЛ БИ», testers 2026-12-08).
    if (click && !(native_ && engineer_car_ == native_car_)) {
        LegacyCab* through = helping_ ? helper_cab_.get() : legacy_.get();
        const bool own = helping_ || engineer_car_ == cab_car_;
        const auto car = helping_ ? engineer_car_ : own ? SIZE_MAX : engineer_car_;
        if (const auto* layout = cab->screen_layout(); layout && through && (own || through->has_cab(engineer_car_))) {
            const auto hit = layout->pick(through->output_of(car), origin, along, 4.0f);
            if (hit && screen_takes_click(*hit, hovered_)) {
                through->click_screen(hit->display, hit->object, car);
                std::cout << trf("the engineer clicks object %zu of the screen %u (ID %d) with the mouse", hit->object, hit->display,
                                 hit->id)
                          << std::endl;
                return;
            }
        }
    }
    // The wheel turns handles only (CONTROLLERX / CONTROLLERY, the ones a
    // drag moves, or the piece of one); over a button or a switch it is as
    // off the controls, so leaning in to read the КЛУБ no longer pressed
    // its keys (openRTS).
    float wheel = hovered_ && hovered_->control ? scroll : 0.0f;
    if (wheel != 0.0f) {
        const auto& all = cab->description().switches;
        const auto root = cab->description().root_switch(all[hovered_->index].id);
        bool handle = false;
        for (const auto& each : all) {
            if (each.id == root || each.id == all[hovered_->index].id) {
                handle = handle || (each.flags & (formats::cab_controller_x | formats::cab_controller_y)) != 0;
            }
        }
        if (!handle) wheel = 0.0f;
    }
    // The wheel off the controls at the chair: the head nearer to what the
    // cursor points at, or back.
    if (scroll != 0.0f && wheel == 0.0f && engineer_.mode() == Engineer::Mode::seated) {
        engineer_.lean(along, scroll);
        if (!click) return;
    }
    if (!hovered_ || !hovered_->control || (!click && wheel == 0.0f)) return;
    if (helping_) {
        // The engineer's cab: what his DLLs showed of it has to be here.
        if (!helper_cab_ || !helper_cab_->has_cab(engineer_car_)) {
            message_ = tr("The engineer's cab has not come over the network yet.");
            return;
        }
        const auto& all = cab->description().switches;
        const auto id = cab->description().root_switch(all[hovered_->index].id);
        std::size_t index = hovered_->index;
        for (std::size_t k = 0; k < all.size(); ++k) {
            if (all[k].id == id) {
                index = k;
                break;
            }
        }
        if (click && helper_cab_->grab(id, cab->switch_frames_per_state(index), engineer_car_)) {
            drag_cursor_ = cursor;
        } else if (click) {
            helper_cab_->click(id, 0, shift, engineer_car_);
        }
        if (wheel != 0.0f) helper_cab_->click(id, wheel > 0.0f ? 1 : -1, false, engineer_car_);
        return;
    }
    if (native_ && engineer_car_ == native_car_) {
        // A native plugin's cab: RTS's click step, the wheel one way.
        const auto id = cab->description().switches[hovered_->index].id;
        if (click) native_operate(id, 0);
        if (wheel != 0.0f) native_operate(id, wheel > 0.0f ? 1 : -1);
        return;
    }
    // The cab driven from, or the interior of another car whose DLL has it
    // (a salon's stop valves: the brakes library reads that car's switches).
    const bool driven = engineer_car_ == cab_car_ && legacy_ && legacy_->player() == cab_car_;
    const bool visited = !driven && legacy_ && engineer_car_ != cab_car_ && legacy_->has_cab(engineer_car_);
    if (!driven && !visited) {
        if (!legacy_) {
            message_ = tr("Without a DLL the train is driven with the keys (Home / End, Page Up / Page Down, [ ])");
            return;
        }
        message_ = tr("The controls work in the cab you drive from.");
        return;
    }
    const auto car = driven ? SIZE_MAX : engineer_car_;
    // A piece that follows another (ParentObject: the EP1M's blind) is worked
    // through the one it follows: taking any piece takes the whole blind.
    const auto& switches = cab->description().switches;
    const auto id = cab->description().root_switch(switches[hovered_->index].id);
    std::size_t index = hovered_->index;
    for (std::size_t k = 0; k < switches.size(); ++k) {
        if (switches[k].id == id) {
            index = k;
            break;
        }
    }
    // A CONTROLLERX / CONTROLLERY control: a press takes hold of it and only
    // moving the mouse moves it (RTS 0x4121BC); a quick click (let go within
    // the frame) leaves it where it is, it does not toggle.
    (void)held;
    if (click && legacy_->grab(id, cab->switch_frames_per_state(index), car)) {
        drag_cursor_ = cursor;
    } else if (click) {
        legacy_->click(id, 0, shift, car);
    }
    if (wheel != 0.0f) legacy_->click(id, wheel > 0.0f ? 1 : -1, false, car);
}

// ---------------------------------------------------------------------------
// The car menu (RTS Num3: 0x415A34 picks, 0x462FC8 builds, 0x463F84 acts).

void TrainView::car_menu_key(const glm::vec3& eye, const glm::mat4& view_projection, const glm::vec2 aim) {
    if (car_menu_) {
        car_menu_.reset();
        car_menu_choice_.reset();
        return;
    }
    // RTS picks only off the cab (rts1.exe 0x415A34: no current locomotive,
    // or the engineer on foot).
    if (viewing_inside() || !placed()) return;
    const auto best = pick_car_menu(eye, view_projection, aim);
    if (best && !car_menu_items(best->first).empty()) {
        car_menu_ = best->first;
        last_car_menu_ = best->first;
    }
}

std::optional<float> TrainView::car_menu_score(const glm::vec3& eye, const glm::mat4& view_projection, const glm::vec2 aim) const {
    if (car_menu_ || viewing_inside() || !placed()) return std::nullopt;
    const auto best = pick_car_menu(eye, view_projection, aim);
    if (!best || car_menu_items(best->first).empty()) return std::nullopt;
    return best->second;
}

std::optional<std::pair<TrainView::CarMenu, float>> TrainView::pick_car_menu(const glm::vec3& eye, const glm::mat4& view_projection,
                                                                             const glm::vec2 aim) const {
    // On the screen: how far from the aim it shows (clip x / y), else none.
    const auto off_aim = [&](const glm::vec3& p) -> std::optional<float> {
        const glm::vec4 clip = view_projection * glm::vec4{p, 1.0f};
        if (!(clip.w > 0.0f && std::abs(clip.x) <= clip.w && std::abs(clip.y) <= clip.w)) return std::nullopt;
        return glm::distance(glm::vec2{clip.x, clip.y} / clip.w, aim);
    };
    std::optional<CarMenu> best;
    float best_score = 1e9f;
    // Nearest to the aim; of two alike on the screen, the nearer one.
    const auto offer = [&](const glm::vec3& p, const float reach, const CarMenu& menu) {
        const float d = glm::distance(p, eye);
        if (d >= reach) return;
        const auto screen = off_aim(p);
        if (!screen) return;
        const float score = *screen + 0.01f * d;
        if (score < best_score) {
            best_score = score;
            best = menu;
        }
    };
    for (std::size_t u = 0; u < units_.size(); ++u) {
        const auto& unit = units_[u];
        if (!unit.train || unit.current.empty()) continue;
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i) {
            const auto& state = states[i];
            const auto* definition = unit.cars[i].definition;
            if (!definition) continue;
            const auto body = body_pose(unit, i, false);
            if (!body) continue;
            const float length = definition->length > 1.0f ? definition->length : 20.0f;
            const float width = definition->width > 1.0f ? definition->width : 3.1f;
            const auto at = [&](const float y, const float z) { return glm::vec3{body->transform * glm::vec4{0.0f, y, z, 1.0f}}; };
            // The shape's +z end faces the train front unless the car is turned.
            const bool shape_front_is_train_front = !state.flipped;
            // Couplings 1 m above the rails at the car's ends, within 5 m,
            // of a standing car or one of the driven train.
            if (std::abs(state.velocity) < 0.1f || u == 0) {
                for (const float side : {1.0f, -1.0f}) {
                    offer(at(1.0f, side * length * 0.5f), 5.0f,
                          CarMenu{.coupling = true, .train = unit.train->id(), .car = i, .front = (side > 0.0f) == shape_front_is_train_front});
                }
            }
            // Bogies at the rails, within twice the car's width, of a car
            // slower than 3 m/s or of the driven train (RTS leaves out the
            // player's locomotive; here its bogies are offered too).
            if (std::abs(state.velocity) < 3.0f || u == 0) {
                for (const float side : {1.0f, -1.0f}) {
                    const bool train_front = (side > 0.0f) == shape_front_is_train_front;
                    float z = train_front ? state.bogie_ahead : state.bogie_behind;
                    if (z <= 0.0f) z = length * 0.25f;
                    offer(at(0.0f, side * z), 2.0f * width, CarMenu{.coupling = false, .train = unit.train->id(), .car = i, .front = train_front});
                }
            }
        }
    }
    if (!best) return std::nullopt;
    return std::pair{*best, best_score};
}

std::vector<TrainView::CargoCar> TrainView::cargo_cars(const glm::vec3& near, const float range) {
    std::vector<CargoCar> out;
    for (std::size_t u = 0; u < units_.size(); ++u) {
        auto& unit = units_[u];
        if (!unit.train || unit.current.empty()) continue;
        // Another's train is loaded by whoever runs it, not by a pickup
        // switched on here; the one we are aboard is ours to load.
        if (others_trains_.contains(unit.train->id()) && unit.train->id() != helping_) continue;
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i) {
            auto& car = unit.cars[i];
            const bool engine = car.definition && car.definition->engine.has_value();
            if ((!car.cargo && !engine) || !car.definition) continue;
            const float length = car.definition->length > 1.0f ? car.definition->length : 20.0f;
            const auto body = body_pose(unit, i, false);
            if (!body || glm::distance(glm::vec3{body->transform[3]}, near) > range + length) continue;
            char label[160];
            std::snprintf(label, sizeof label, "%zu. %s", i + 1, car.file.c_str());
            out.push_back({.unit = u,
                           .car = i,
                           .transform = body->transform,
                           .speed = std::abs(states[i].velocity),
                           .length = length,
                           .cargo = car.cargo ? &*car.cargo : nullptr,
                           .label = label,
                           .train = unit.train.get(),
                           .engine = engine,
                           .diesel = engine && car.definition->engine->kind == formats::EngineKind::diesel});
        }
    }
    return out;
}

simulation::CarCargo* TrainView::car_cargo(const std::size_t unit, const std::size_t car) {
    if (unit >= units_.size() || car >= units_[unit].cars.size()) return nullptr;
    auto& c = units_[unit].cars[car];
    return c.cargo ? &*c.cargo : nullptr;
}

const simulation::CarCargo* TrainView::cargo_of(const std::uint32_t key) const {
    const auto at = find_car(key);
    if (!at) return nullptr;
    const auto& c = units_[at->first].cars[at->second];
    return c.cargo ? &*c.cargo : nullptr;
}

void TrainView::cargo_changed(const std::size_t unit, const std::size_t car) {
    if (unit >= units_.size() || car >= units_[unit].cars.size()) return;
    auto& c = units_[unit].cars[car];
    if (!c.cargo || !c.definition) return;
    // The car's own definition (TrainView::stock_ owns it, made for it alone
    // in make_unit_from): the physics reads its mass each step.
    const_cast<formats::WagonDefinition*>(c.definition)->mass = c.base_mass + c.cargo->load_mass();
    if (units_[unit].train) cargo_dirty_.insert({units_[unit].train->id(), car});
}

std::optional<glm::mat4> TrainView::car_body(const std::size_t unit, const std::size_t car) const {
    if (unit >= units_.size() || car >= units_[unit].cars.size()) return std::nullopt;
    const auto body = body_pose(units_[unit], car, false);
    if (!body) return std::nullopt;
    return body->transform;
}

std::vector<TrainView::CargoChange> TrainView::take_cargo_changes(const double now) {
    std::vector<CargoChange> out;
    if (cargo_dirty_.empty() || (cargo_sent_at_ >= 0.0 && now - cargo_sent_at_ < 0.5)) return out;
    cargo_sent_at_ = now;
    for (const auto& [train, car] : std::exchange(cargo_dirty_, {})) {
        const auto* unit = find_unit(train);
        if (!unit || car >= unit->cars.size() || !unit->cars[car].cargo) continue;
        auto loads = unit->cars[car].cargo->loads();
        for (auto& load : loads) load.arriving = 0, load.lift = 0.0f;
        out.push_back({train, car, std::move(loads)});
    }
    return out;
}

void TrainView::apply_remote_cargo(const std::uint64_t train, const std::size_t car, std::vector<simulation::CarLoad> loads) {
    auto* unit = find_unit(train);
    if (!unit || car >= unit->cars.size()) return;
    auto& c = unit->cars[car];
    if (!c.cargo || !c.definition) return;
    c.cargo->restore(std::move(loads));
    const_cast<formats::WagonDefinition*>(c.definition)->mass = c.base_mass + c.cargo->load_mass();
}

std::string TrainView::car_menu_report() const {
    if (!last_car_menu_) return "no car menu";
    const auto& menu = car_menu_ ? *car_menu_ : *last_car_menu_;
    std::string text = std::string(menu.coupling ? "coupling" : "bogie") + " of car " + std::to_string(menu.car + 1)
        + (menu.front ? " (front)" : " (rear)") + (car_menu_ ? ", open:" : ", closed");
    if (car_menu_) {
        for (const auto& item : car_menu_items(menu)) text += std::string(" [") + std::to_string(item.id) + " " + item.label + "]";
    }
    if (const auto* unit = find_unit(menu.train)) {
        const auto& cars = unit->train->cars();
        char line[160];
        for (std::size_t i = menu.car > 0 ? menu.car - 1 : 0; i < cars.size() && i <= menu.car + 1; ++i) {
            std::snprintf(line, sizeof line, "; car %zu ends 0x%02X open 0x%X chocks 0x%X valves 0x%02X handbrake %.2f pipe %.2f cylinder %.2f",
                          i + 1, cars[i].pipe_ends, cars[i].coupler_open, cars[i].chocks, cars[i].valves, cars[i].handbrake, cars[i].pipe,
                          cars[i].cylinder);
            text += line;
        }
        text += "; " + std::to_string(cars.size()) + " cars in the train";
        // At a free end: the train it meets ("Couple" needs it within the couplers' reach, both standing).
        const bool free_end = menu.coupling && (menu.front ? menu.car == 0 : menu.car + 1 == cars.size());
        if (free_end) {
            std::vector<simulation::Train*> trains;
            for (const auto& u : units_) trains.push_back(u.train.get());
            if (const auto contact = simulation::end_contact(*unit->train, menu.front, trains, 5.0)) {
                const auto& other = contact->other_front ? contact->other->cars().front() : contact->other->cars().back();
                std::snprintf(line, sizeof line, "; meets a train at %.3f m, speeds %.3f / %.3f m/s", contact->gap,
                              cars[menu.car].velocity, other.velocity);
                text += line;
            } else {
                text += "; meets no train within 5 m";
            }
        }
    } else {
        text += "; its train is gone";
    }
    if (!message_.empty()) text += "; message: " + message_;
    return text;
}

std::string TrainView::air_report() const {
    std::string text;
    char line[320];
    const auto kind_text = [](const simulation::DistributorKind kind) {
        return kind == simulation::DistributorKind::vr483 ? "483" : kind == simulation::DistributorKind::vr292 ? "292" : "305";
    };
    for (const auto& unit : units_) {
        if (unit.role != Role::driven) continue;
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            const auto& c = states[i];
            if (!c.definition) continue;
            if (!c.definition->engine) {
                // A wagon: the first and the last.
                if (i + 1 != states.size() && (i == 0 || !states[i - 1].definition->engine)) continue;
                std::snprintf(line, sizeof line, "%scar %zu (%s) pipe %.2f aux %.2f cyl %.2f ep %.2f/%d", text.empty() ? "" : ", ", i + 1,
                              kind_text(simulation::distributor_kind(*c.definition)), c.pipe, c.auxiliary, c.cylinder, c.ep,
                              static_cast<int>(c.ep_command));
                text += line;
                continue;
            }
            const auto* asked = unit.train->demands_of(i);
            const auto* out = legacy_ ? legacy_->output(i) : nullptr;
            std::snprintf(line, sizeof line,
                          "%scar %zu (%s%s) pipe %.2f aux %.2f cyl %.2f ind %.2f mr %.2f ep %.2f/%d; asks UR %.2f ep %.2f/%d systems %u; dll systems %u",
                          text.empty() ? "" : ", ", i + 1, kind_text(simulation::distributor_kind(*c.definition)),
                          simulation::sensor418_fitted(*c.definition) ? "+418" : "", c.pipe,
                          c.auxiliary, c.cylinder, c.independent, c.main_reservoir, c.ep,
                          static_cast<int>(c.ep_command), asked ? asked->equalising : -9.0f, asked ? asked->ep_value : -9.0f,
                          asked ? static_cast<int>(asked->ep_command) : -9, asked ? static_cast<unsigned>(asked->systems) : 0u,
                          out && out->has_engine ? static_cast<unsigned>(out->engine.systems) : 0u);
            text += line;
            // The 254's say: its independent brake, its I (the train brake
            // let off), the distributor's side and a cylinder held after I.
            if (asked) {
                std::snprintf(line, sizeof line, " [254 %.2f%s, control %.2f, channel %.2f, held %.2f, flags 0x%x]", asked->independent_brake,
                              asked->release_train_brake ? " I" : "", c.control, c.distributor_channel, c.release_hold,
                              out && out->has_engine ? static_cast<unsigned>(out->loco_flags) : 0u);
                text += line;
            }
            if (asked && asked->cab_brakes) {
                const auto& r = *asked->cab_brakes;
                std::snprintf(line, sizeof line, " (cab: lamps %d%d%d, ТМ %d, %.0f V %.1f A)", r.lamp_ep_on ? 1 : 0, r.lamp_ep_hold ? 1 : 0,
                              r.lamp_ep_brake ? 1 : 0, r.lamp_pipe ? 1 : 0, r.ep_volts, r.ep_amps);
                text += line;
                // The lamp ТМ as the cab shows it (cab_state's displays: BR_LAMPTM).
                if (unit.train == units_.front().train && c.definition->engine) {
                    if (const auto* shown = cab_state(i)) {
                        for (const auto& ids : brakes_parameters_of(*c.definition->engine).cabs) {
                            if (ids.lamp_pipe < 0 || static_cast<std::size_t>(ids.lamp_pipe) >= shown->displays.size()) continue;
                            std::snprintf(line, sizeof line, " [shown ТМ %d: %u]", ids.lamp_pipe,
                                          shown->displays[static_cast<std::size_t>(ids.lamp_pipe)].state);
                            text += line;
                        }
                    }
                }
            }
        }
    }
    return text;
}

std::string TrainView::systems_report() const {
    std::string text = std::to_string(light_glows_.size()) + " light glows, " + std::to_string(light_beams_.size()) + " beams, "
        + std::to_string(interior_lights_.size()) + " cab lamps, " + std::to_string(cab_texture_changes_) + " cab texture changes";
    if (native_) text += "; native plugin '" + native_->plugin_name() + "' on car " + std::to_string(native_car_ + 1);
    char line[200];
    for (const auto& unit : units_) {
        const auto& states = unit.train->cars();
        std::size_t lit = 0;
        for (const auto& car : unit.cars) lit += lights_of(car).shining();
        std::snprintf(line, sizeof line, "; %s (%s, %zu cars, %s air): lights %zu", unit.name.c_str(),
                      unit.role == Role::driven ? "driven" : unit.role == Role::ai ? "ai" : "standing", unit.cars.size(),
                      "realistic", lit);
        text += line;
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            const auto& c = states[i];
            if (!c.definition->engine) continue;
            std::snprintf(line, sizeof line, ", car %zu panto 0x%X line %.0f V %.0f A heat %.0f%s cables 0x%X%s", i + 1,
                          pantographs_of(unit.cars[i]).wanted, c.line_voltage, c.line_current, c.line_heat, c.line_burnt ? " BURNT" : "",
                          c.cables, c.sanding ? " sanding" : "");
            text += line;
        }
    }
    for (const auto& load : electrification_->substation_loads()) {
        std::snprintf(line, sizeof line, "; substation %u phase %u %.2f MW", load.substation, load.phase, load.power / 1e6f);
        text += line;
    }
    // What the DLLs get of the world: the track item list (RTSGetTrackItems)
    // and the signals with their route database entry (RTSSignalData).
    if (legacy_ && legacy_->driver()) {
        const auto& world = legacy_->world();
        const auto* feed = &legacy_->driver()->route_feed();
        const auto& milepost = feed->milepost();
        std::size_t ahead = 0, under = 0, behind = 0, named = 0, signals = 0;
        for (const auto& e : world.track_items)
            (e.pos == dllhost::item_ahead ? ahead : e.pos == dllhost::item_under ? under : behind) += 1;
        for (const auto* list : {&world.alsn_ahead, &world.alsn_behind, &world.alsn_passing}) {
            for (const auto& s : *list) {
                ++signals;
                if (s.unit >= 0) ++named;
            }
        }
        std::snprintf(line, sizeof line,
                      "; dll items %zu ahead %zu under %zu behind (searched %.0f / %.0f m, asked %.0f m), alsn signals %zu, %zu with an entry",
                      ahead, under, behind, feed->items_searched(0), feed->items_searched(1), legacy_->items_wanted(), signals, named);
        text += line;
        // Where the player is: the DLLs' player engine, the cab and the engineer (car numbers from 1).
        const char* mode = engineer_.mode() == Engineer::Mode::seated ? "seated"
                         : engineer_.mode() == Engineer::Mode::standing ? "standing"
                         : engineer_.mode() == Engineer::Mode::outside ? "outside" : "off";
        std::snprintf(line, sizeof line, "; dll player car %zu, cab car %zu, engineer %s in car %zu", legacy_->player() + 1, cab_car_ + 1,
                      mode, engineer_car_ + 1);
        text += line;
        // Engine::CurrentMilepost as the DLLs get it (RTS's, by the km posts;
        // not the F5 ordinate).
        std::snprintf(line, sizeof line, "; milepost %s %.3f km%s at %.1f km/h", milepost.known ? "" : "(none)", milepost.base,
                      milepost.decreasing ? " falling" : "", units_.empty() ? 0.0 : units_.front().train->speed() * 3.6);
        text += line;
        // The host's trains: the driven one, then the parts cut off from it.
        text += "; dll host trains " + std::to_string(legacy_->trains()) + " (";
        for (std::size_t t = 0; t < legacy_->trains(); ++t) {
            std::size_t engines = 0, bound = 0;
            for (std::size_t i = 0; i < legacy_->train_size(t); ++i) {
                if (!legacy_->has_dll(t, i)) continue;
                ++engines;
                if (const auto* out = legacy_->output(t, i); out && (out->loco_flags & 0x20)) ++bound;
            }
            text += (t ? ", " : "") + std::to_string(legacy_->train_size(t)) + " cars " + std::to_string(bound) + "/"
                + std::to_string(engines) + " DLLs bound";
        }
        text += ")";
    }
    // The cab's lamps as its DLL lights them (state by .sd ID): an ALSN that
    // stays dark is the DLL's (its power off) or the drawing's.
    if (cab_ && legacy_) {
        if (const auto* out = legacy_->output(cab_car_)) {
            std::string lamps;
            for (const auto& d : cab_->description().displays) {
                if (d.type != formats::CabDisplayType::lamp || d.id >= out->displays.size()) continue;
                lamps += " " + std::to_string(d.id) + "/" + d.name + "=" + std::to_string(out->displays[d.id].state);
            }
            text += "; cab lamps:" + lamps;
            std::string on;
            for (std::size_t k = 0; k < out->switches.size(); ++k)
                if (out->switches[k].state != 0) on += " " + std::to_string(k) + "=" + std::to_string(out->switches[k].state);
            text += "; cab switches not at 0:" + on;
            // The locomotive signal lights (LocomotiveSignalization): the DLL's
            // aspect, the engine's ALSNOn (0: all out), the lights' nodes.
            if (!cab_->description().signalization.lights.empty()) {
                text += "; signalization aspect " + std::to_string(out->cab_aspect) + " of " + std::to_string(cab_->description().signalization.aspects.size())
                    + ", ALSNOn " + (out->has_engine ? std::to_string(static_cast<std::int16_t>(out->engine.alsn_on)) : std::string("-")) + ", nodes";
                for (const auto node : cab_->signal_light_nodes()) text += " " + std::to_string(node);
            }
        }
    }
    // The cab screens' labels: what the DLL wrote, and how much of it shows.
    if (const auto* layout = cab_ ? cab_->screen_layout() : nullptr) {
        std::size_t shown = 0, partly = 0;
        std::string labels;
        for (const auto& l : layout->labels_seen()) {
            if (l.shown) ++shown;
            if (l.shown && l.drawn < l.chars) ++partly;
            labels += " " + std::to_string(l.display) + "/" + std::to_string(l.object) + (l.shown ? "" : "(hidden)") + "'"
                + trainplugin::utf16_to_utf8(l.text) + "'";
            if (l.drawn < l.chars) labels += "[" + std::to_string(l.drawn) + "/" + std::to_string(l.chars) + "]";
        }
        text += "; screen labels with a text " + std::to_string(layout->labels_seen().size()) + ", shown " + std::to_string(shown)
            + ", shown in part " + std::to_string(partly) + ":" + labels;
    }
    // The next cars' rooms seen through his car's passage doors (openRTS).
    if (!neighbour_room_keys_.empty()) {
        text += "; next rooms";
        for (const auto key : neighbour_room_keys_) {
            const auto at = find_car(key);
            const auto* room = at && at->first == 0 ? const_cast<TrainView*>(this)->car_cab(0, at->second, false) : nullptr;
            if (!room) continue;
            bool through = false;
            std::string sight;
            for (const auto& r : neighbour_rooms_now_) {
                if (r.car != at->second) continue;
                through = true;
                // The shader's test on the CPU: the line from the eye to the
                // middle of that car, 1.5 m over its floor, through the doorway?
                const auto& unit = units_.front();
                const auto body = body_pose(unit, r.car, true);
                if (!body || r.portal >= portals_.size()) continue;
                const auto& p = portals_[r.portal];
                const glm::vec3 target{body->transform * glm::vec4{0.0f, 2.8f, 0.0f, 1.0f}};
                const glm::vec3 n = glm::cross(p.across, p.up);
                const glm::vec3 along = target - portal_eye_;
                const float towards = glm::dot(n, along);
                const float t = std::abs(towards) > 1e-6f ? glm::dot(n, p.centre - portal_eye_) / towards : -1.0f;
                const glm::vec3 hit = portal_eye_ + along * t - p.centre;
                const bool in = t > 0.0f && t < 1.0f && std::abs(glm::dot(hit, p.across)) <= p.half_across
                                && std::abs(glm::dot(hit, p.up)) <= p.half_up;
                char seen[160];
                std::snprintf(seen, sizeof seen, " (doorway %.2f m from the eye, %.2f x %.2f m, the gangway %.2f .. %.2f m beyond; its middle %s it)",
                              glm::distance(portal_eye_, p.centre), p.half_across * 2.0f, p.half_up * 2.0f, p.near_cut, p.far_cut,
                              in ? "seen through" : "NOT seen through");
                sight = seen;
            }
            text += " car " + std::to_string(at->second + 1) + " " + room->shape().str() + (room->bound() ? " loaded" : " loading")
                + (through ? " seen through its doorway" + sight : " (not drawn: the door shut, or not looked at)");
        }
        text += ", doorways " + std::to_string(portals_.size());
    }
    // The engineer's room and the share of the outside heard there (docs/sound.md).
    if (listener_cab_) {
        const auto& areas = listener_cab_->description().areas;
        const auto room = listener_room_ >= 0 && static_cast<std::size_t>(listener_room_) < areas.size()
            ? areas[static_cast<std::size_t>(listener_room_)].name
            : std::string("none");
        std::snprintf(line, sizeof line, "; listener room %s outside %.2f", room.c_str(), outside_gain_);
        text += line;
    }
    return text;
}

std::vector<TrainView::CarMenuItem> TrainView::car_menu_items(const CarMenu& menu) const {
    std::vector<CarMenuItem> items;
    const auto* unit = find_unit(menu.train);
    if (!unit || menu.car >= unit->train->cars().size()) return items;
    const auto& cars = unit->train->cars();
    const auto& car = cars[menu.car];
    if (!menu.coupling) {
        // Bogie (0x462FC8 type 2).
        const auto chock = menu.front ? simulation::chock_front : simulation::chock_rear;
        if (car.chocks & chock) {
            items.push_back({menu.front ? 1 : 3, "Remove drag"});
        } else {
            items.push_back({menu.front ? 2 : 4, "Place drag"});
        }
        if (car.handbrake <= 0.01f) {
            items.push_back({6, "Apply handbrake"});
        } else {
            items.push_back({5, "Release handbrake"});
        }
        if (car.valves & simulation::valve_release) {
            items.push_back({12, "Shut release valve"});
        } else if (car.definition->brakes.equipment & 0xB) {
            items.push_back({11, "Open release valve"});
        }
        if (car.valves & simulation::valve_emergency) items.push_back({7, "Shut emergency valve"});
        // openRTS: this bogie's brake shoes (their friction under the
        // realistic air), the label saying which they are; a car braking
        // by ORTSBrakeForce alone too (its shoes, flats and their repair
        // were missing from its menu).
        if (car.definition->brakes.max_brake_force > 0.0f || car.definition->brakes.realistic_brake_force > 0.0f) {
            // The menu's bogie is the one towards the train's front or rear;
            // the shoes are kept by the car's own ends.
            const std::size_t own = menu.front != car.flipped ? 0 : 1;
            // The freight cars' auto mode keeps a freight car's composite.
            const auto in_use = unit->train->brake_shoe(menu.car, own);
            if (unit->train->settings().freight_auto_mode && car.definition->kind == formats::WagonKind::freight) {
                items.push_back({53, "Brake shoes: composite, the freight cars' auto mode"});
            } else {
                switch (car.shoes[own]) {
                case formats::BrakeShoe::composite: items.push_back({43, "Brake shoes: composite (switch to wood)"}); break;
                case formats::BrakeShoe::wood: items.push_back({43, "Brake shoes: wood (switch to cast iron)"}); break;
                case formats::BrakeShoe::disc: items.push_back({43, "Brake shoes: disc brakes (switch to cast iron)"}); break;
                default: items.push_back({43, "Brake shoes: cast iron (switch to composite)"}); break;
                }
            }
            const auto& shoe = car.shoe_state[own];
            if (shoe.wear >= 0.3f || shoe.burning) items.push_back({44, shoe.wear >= 1.0f ? "Brake shoes burnt away (fit new ones)" : "Brake shoes worn or alight (fit new ones)"});
            if (car.flat[own] >= 0.1f) items.push_back({47, "Wheel flat on this bogie (change the wheel sets)"});
            if (std::any_of(cars.begin(), cars.end(), [](const simulation::CarState& c) { return (std::max)(c.flat[0], c.flat[1]) >= 0.1f; })) {
                items.push_back({48, "Change the wheel sets with flats on the whole train"});
            }
            // The whole train at once: new shoes, or the same kind as here.
            items.push_back({45, "New brake shoes on the whole train"});
            switch (in_use) {
            case formats::BrakeShoe::composite: items.push_back({46, "Composite shoes on the whole train (as here)"}); break;
            case formats::BrakeShoe::wood: items.push_back({46, "Wooden shoes on the whole train (as here)"}); break;
            case formats::BrakeShoe::disc: items.push_back({46, "Disc brakes on the whole train (as here)"}); break;
            default: items.push_back({46, "Cast-iron shoes on the whole train (as here)"}); break;
            }
        }
        // openRTS: the distributor's switches, with the realistic air (RTS's
        // triple valve has none). The label says the position it is in.
        if ((car.definition->brakes.system & 5)) {
            const auto& modes = car.distributor;
            if (simulation::distributor_kind(*car.definition) == simulation::DistributorKind::vr483) {
                if (unit->train->settings().freight_auto_mode && car.definition->kind == formats::WagonKind::freight &&
                    simulation::distributor_kind(*car.definition) == simulation::DistributorKind::vr483) {
                    // Medium always, the auto mode 265А-1 sets the ТЦ by the load.
                    items.push_back({54, "Distributor: medium mode, auto mode 265А-1 (show the load)"});
                } else {
                    switch (simulation::effective_load(modes.load, car.definition->mass)) {
                    case simulation::DistributorLoad::empty: items.push_back({40, "Distributor: empty mode (switch to medium)"}); break;
                    case simulation::DistributorLoad::medium: items.push_back({40, "Distributor: medium mode (switch to loaded)"}); break;
                    default: items.push_back({40, "Distributor: loaded mode (switch to empty)"}); break;
                    }
                }
                items.push_back({41, modes.mountain ? "Distributor: mountain mode (switch to flat)" : "Distributor: flat mode (switch to mountain)"});
            } else {
                switch (modes.plug) {
                case simulation::DistributorPlug::short_train: items.push_back({42, "Distributor plug: К, short train (switch to Д)"}); break;
                case simulation::DistributorPlug::long_train: items.push_back({42, "Distributor plug: Д, long train (switch to УВ)"}); break;
                default: items.push_back({42, "Distributor plug: УВ, accelerator off (switch to К)"}); break;
                }
            }
            // The car's air, three things (2026-11-20, as the player asked):
            // its distributor, its ЭПТ, a locomotive's 418. RTS content
            // cannot tell a multiple unit's car (305-001) from a coach
            // (305-000), nor a freight locomotive's 483 from an EP one's 305.
            // Chosen here for the car's type and kept in a mod (docs/train.md).
            const bool chosen = car.definition->brakes.distributor_in_companion;
            const auto kind = simulation::distributor_kind(*car.definition);
            if (kind == simulation::DistributorKind::vr483) {
                items.push_back({49, chosen ? "Distributor: 483, freight, chosen in a mod (switch to 292, passenger)"
                                            : "Distributor: 483, freight, by the car's type (switch to 292, passenger, kept in a mod)"});
            } else {
                items.push_back({49, chosen ? "Distributor: 292, passenger, chosen in a mod (switch to 483, freight)"
                                            : "Distributor: 292, passenger, by the car's type (switch to 483, freight, kept in a mod)"});
                // The ЭПТ: an ЭВР 305 beside the 292 (a 483 has none).
                switch (kind) {
                case simulation::DistributorKind::vr292:
                    items.push_back({51, chosen ? "EP brake: none, chosen in a mod (fit an EVR 305-000)"
                                                : "EP brake: none, by the car's type (fit an EVR 305-000, kept in a mod)"});
                    break;
                case simulation::DistributorKind::evr305:
                    items.push_back({51, chosen ? "EP brake: EVR 305-000, chosen in a mod (switch to 305-001, multiple units)"
                                                : "EP brake: EVR 305-000, by the car's type (switch to 305-001, multiple units, kept in a mod)"});
                    break;
                default:
                    items.push_back({51, chosen ? "EP brake: EVR 305-001 (multiple units), chosen in a mod (take it off)"
                                                : "EP brake: EVR 305-001 (multiple units), by the car's type (take it off, kept in a mod)"});
                    break;
                }
            }
            // The 418 (openRTS's brakes; cab_brakes.hpp): a locomotive's,
            // with the 483 only.
            if (car.definition->kind == formats::WagonKind::engine) {
                const auto sensor = car.definition->brakes.sensor418;
                if (kind != simulation::DistributorKind::vr483) {
                    items.push_back({52, "418 sensor (openRTS brakes): none, a 292 has none (only with a 483)"});
                } else if (sensor.value_or(true)) {
                    items.push_back({52, sensor ? "418 sensor (openRTS brakes): fitted, chosen in a mod (take it off)"
                                                : "418 sensor (openRTS brakes): fitted, as the 483 gives (take it off, kept in a mod)"});
                } else {
                    items.push_back({52, "418 sensor (openRTS brakes): taken off in a mod (fit it)"});
                }
            }
            // The same on every car of the train (the locomotives keep theirs).
            if (car.definition->kind != formats::WagonKind::engine) {
                switch (simulation::distributor_kind(*car.definition)) {
                case simulation::DistributorKind::vr483: items.push_back({50, "Distributor 483 on every car of the train (as here, kept in a mod)"}); break;
                case simulation::DistributorKind::vr292: items.push_back({50, "Distributor 292 on every car of the train (as here, kept in a mod)"}); break;
                case simulation::DistributorKind::evr305:
                    items.push_back({50, "EVR 305-000 on every car of the train (as here, kept in a mod)"});
                    break;
                default: items.push_back({50, "EVR 305-001 on every car of the train (as here, kept in a mod)"}); break;
                }
            }
        }
        // RTS: a freight car with cargo (FreightAnim with a mass or a cargo type).
        if (menu.car < unit->cars.size() && car.definition->kind == formats::WagonKind::freight) {
            const auto& freight = unit->cars[menu.car].freight;
            const auto& loaded = unit->cars[menu.car].cargo;
            if (std::any_of(freight.begin(), freight.end(), [](const formats::ConsistFreight& f) { return f.mass > 0.0f || !f.cargo_type.empty(); })
                || (loaded && !loaded->empty()))
                items.push_back({8, "Cargo information"});
        }
        return items;
    }
    // Coupling (0x462FC8 type 1): the car ahead of the joint and the one behind.
    const simulation::CarState* ahead = nullptr;
    const simulation::CarState* behind = nullptr;
    if (menu.front) {
        behind = &car;
        if (menu.car > 0) ahead = &cars[menu.car - 1];
    } else {
        ahead = &car;
        if (menu.car + 1 < cars.size()) behind = &cars[menu.car + 1];
    }
    const auto coupler = [](const simulation::CarState& c, const bool train_front) -> const formats::Coupling& {
        return train_front ? (c.flipped ? c.definition->couplings[0] : c.definition->couplings[1])
                           : (c.flipped ? c.definition->couplings[1] : c.definition->couplings[0]);
    };
    if (ahead && behind) {
        // Bar couplers at both ends stay together.
        if (coupler(*ahead, false).type != 1 || coupler(*behind, true).type != 1) items.push_back({1, "Uncouple"});
        if ((ahead->pipe_ends & simulation::pipe_cock_rear) && (behind->pipe_ends & simulation::pipe_cock_front)) {
            items.push_back({9, "Open end valves"});
        } else {
            items.push_back({8, "Close end valves"});
        }
        if ((ahead->pipe_ends & simulation::pipe_hose_rear) || (behind->pipe_ends & simulation::pipe_hose_front)) {
            items.push_back({3, "Connect train pipe"});
        } else {
            items.push_back({2, "Disconnect train pipe"});
        }
        if ((ahead->definition->brakes.system & 4) && (behind->definition->brakes.system & 4)) {
            if ((ahead->pipe_ends & simulation::charging_hose_rear) || (behind->pipe_ends & simulation::charging_hose_front)) {
                items.push_back({5, "Connect charging pipe"});
            } else {
                items.push_back({4, "Disconnect charging pipe"});
            }
        }
        if ((ahead->definition->brakes.system & 2) && (behind->definition->brakes.system & 2)) {
            if ((ahead->pipe_ends & simulation::ep_cable_rear) || (behind->pipe_ends & simulation::ep_cable_front)) {
                items.push_back({7, "Connect EP cable"});
            } else {
                items.push_back({6, "Disconnect EP cable"});
            }
        }
        // The multiple-unit cables (0x462FC8): where the car ahead has one at
        // its rear and the car behind at its front (SMECable / HVBus of the
        // .eng, or of a trailer's Wagon block).
        const auto end_has = [](const simulation::CarState& c, const bool train_front, const bool hv) {
            if (!c.definition) return false;
            const bool own_front = train_front != c.flipped;
            return c.definition->cable_ends(hv)[own_front ? 0 : 1] != 0;
        };
        if (end_has(*ahead, false, false) && end_has(*behind, true, false)) {
            if ((ahead->cables & simulation::cable_sme_rear) && (behind->cables & simulation::cable_sme_front)) {
                items.push_back({11, "Disconnect SME-cable"});
            } else {
                items.push_back({10, "Connect SME-cable"});
            }
        }
        if (end_has(*ahead, false, true) && end_has(*behind, true, true)) {
            if ((ahead->cables & simulation::cable_hv_rear) && (behind->cables & simulation::cable_hv_front)) {
                items.push_back({13, "Disconnect high-voltage bus"});
            } else {
                items.push_back({12, "Connect high-voltage bus"});
            }
        }
        return items;
    }
    // A free end: couple to a train standing at it, its end cock, its coupler held open.
    const bool front = menu.front;
    {
        std::vector<simulation::Train*> trains;
        for (const auto& u : units_) trains.push_back(u.train.get());
        if (const auto contact = simulation::end_contact(*unit->train, front, trains, 5.0)) {
            const auto& other_cars = contact->other->cars();
            const auto& other = contact->other_front ? other_cars.front() : other_cars.back();
            const auto& mine = coupler(car, front);
            const auto& theirs = coupler(other, contact->other_front);
            const double reach = static_cast<double>(mine.r0_tension) + static_cast<double>(theirs.r0_tension);
            const bool standing = std::abs(car.velocity) < 0.01f && std::abs(other.velocity) < 0.01f;
            if (contact->gap < reach && standing) {
                const bool held_open = (car.coupler_open & (front ? simulation::coupler_open_front : simulation::coupler_open_rear))
                    || (other.coupler_open & (contact->other_front ? simulation::coupler_open_front : simulation::coupler_open_rear));
                const bool can = (mine.type != 0 || theirs.type != 0) ? mine.type == theirs.type : held_open && contact->gap <= 0.75 * reach;
                if (can) items.push_back({16, "Couple"});
            }
        }
    }
    if (car.pipe_ends & (front ? simulation::pipe_cock_front : simulation::pipe_cock_rear)) {
        items.push_back({9, "Open end valve"});
        // The pipe's continuity check (testers 2026-12-04): the tail car's
        // end cock opened for 7 s and shut again by itself.
        items.push_back({18, "Open end valve for 10 s (pipe continuity check)"});
    } else if (std::any_of(end_cock_tests_.begin(), end_cock_tests_.end(), [&](const EndCockTest& t) {
                   return t.train == menu.train && t.car == menu.car && t.front == menu.front;
               })) {
        items.push_back({8, "Close end valve (the continuity check's, shuts by itself)"});
    } else {
        items.push_back({8, "Close end valve"});
    }
    if (car.coupler_open & (front ? simulation::coupler_open_front : simulation::coupler_open_rear)) {
        items.push_back({14, "Unlock coupling"});
    } else {
        items.push_back({15, "Lock coupling opened"});
    }
    // A coupler broken in a collision (RTS +14 0x10 / 0x20): fixed in 120 s.
    if (car.coupler_open & (front ? simulation::coupler_broken_front : simulation::coupler_broken_rear)) {
        const bool fixing = repair_ && repair_->train == menu.train && repair_->car == menu.car;
        items.push_back({17, fixing ? "Fixing the coupling..." : "Fix coupling"});
    }
    return items;
}

void TrainView::update_car_menu(const glm::vec3& eye) {
    if (!car_menu_) return;
    const auto menu = *car_menu_;
    const auto* unit = find_unit(menu.train);
    const bool gone = !unit || menu.car >= unit->train->cars().size() || menu.car >= unit->cars.size();
    // RTS closes it when the camera has gone more than 5 m past the car's half length.
    bool far = false;
    if (!gone) {
        if (const auto body = body_pose(*unit, menu.car, false)) {
            const float length = unit->cars[menu.car].definition ? unit->cars[menu.car].definition->length : 20.0f;
            far = glm::distance(glm::vec3{body->transform[3]}, eye) > length * 0.5f + 5.0f;
        }
    }
    if (gone || (!menu.remote && (far || viewing_inside()))) {
        car_menu_.reset();
        car_menu_choice_.reset();
        return;
    }
    if (const auto choice = std::exchange(car_menu_choice_, std::nullopt)) {
        // Only what the menu offers now (the state may have changed since it was drawn).
        const auto items = car_menu_items(menu);
        if (std::none_of(items.begin(), items.end(), [&](const CarMenuItem& item) { return item.id == *choice; })) return;
        car_menu_.reset();
        // Another player's train (or one the server runs) uncoupled: its own
        // openRTS (the server) cuts it, the cut comes back from the server;
        // cut here alone, the train here was not the one it drives (testers
        // 2026-12-04: a second driver's uncoupling went nowhere).
        if (network_game_ && menu.coupling && *choice == 1 && unit->remote) {
            if (std::abs(unit->train->speed()) > 0.1) {
                message_ = tr("stop the train to uncouple");
                return;
            }
            car_actions_.push_back({.train = menu.train, .car = menu.car, .coupling = true, .front = menu.front, .item = 1});
            message_ = tr("Uncoupling: it is done by the game that runs this train.");
            return;
        }
        do_car_menu_item(menu, *choice);
        // For the others (the network): the coupling's uncouple and the
        // cargo's information are not (the uncouple goes as a cut).
        if (network_game_ && !(menu.coupling && *choice == 1) && !(!menu.coupling && *choice == 8))
            car_actions_.push_back({.train = menu.train, .car = menu.car, .coupling = menu.coupling, .front = menu.front, .item = *choice});
    }
}

void TrainView::apply_car_action(const CarAction& action) {
    CarMenu menu;
    menu.coupling = action.coupling;
    menu.train = action.train;
    menu.car = action.car;
    menu.front = action.front;
    menu.remote = true;
    do_car_menu_item(menu, action.item);
}

formats::WagonRules TrainView::stock_rules() const {
    if (!stock_rules_ && vfs_) {
        std::string messages;
        stock_rules_ = simulation::StockRules::load(*vfs_, messages);
        if (!messages.empty()) std::fprintf(stderr, "%s", messages.c_str());
        if (stock_rules_->scripts() > 0) std::fprintf(stderr, "%s\n", trf("stock rules: %zu scripts", stock_rules_->scripts()).c_str());
    }
    if (!stock_rules_) return {};
    if (const auto messages = stock_rules_->take_messages(); !messages.empty()) std::fprintf(stderr, "%s", messages.c_str());
    return stock_rules_->hook();
}

void TrainView::choose_distributor(const Car& chosen, const formats::BrakeDistributor distributor) {
    if (install_root_.empty()) {
        message_ = tr("no installation to keep the mod in");
        return;
    }
    bool listed = false;
    std::string error;
    const auto changed = keep_distributor(chosen, distributor, listed, error);
    if (!error.empty()) {
        message_ = error;
        return;
    }
    const char* name = distributor == formats::BrakeDistributor::inferred ? tr("as its type gives") : formats::brake_distributor_name(distributor);
    message_ = trf("%s: distributor %s on %zu cars, kept in MODS_OPENRTS/%s", chosen.file.c_str(), name, changed, edits_mod().c_str());
    if (listed) message_ += std::string(" ") + tr("(the mod was added to openrts.ini)");
}

void TrainView::choose_distributor_for_train(const Unit& unit, const Car& chosen) {
    if (install_root_.empty() || !chosen.definition) {
        message_ = tr("no installation to keep the mod in");
        return;
    }
    // Every car type of the train but the locomotives' (they keep their own,
    // chosen on each): this car's distributor, as its own type gives it or
    // in the mod's companion (testers, 2026-11-17: as the shoes are).
    const auto kind = simulation::distributor_kind(*chosen.definition);
    std::vector<const Car*> types;
    for (const auto& car : unit.cars) {
        if (!car.definition || car.definition->kind == formats::WagonKind::engine || !(car.definition->brakes.system & 5)) continue;
        const bool seen = std::any_of(types.begin(), types.end(), [&](const Car* t) {
            return t->engine == car.engine && core::fold_case(t->folder) == core::fold_case(car.folder) &&
                   core::fold_case(t->file) == core::fold_case(car.file);
        });
        if (!seen) types.push_back(&car);
    }
    std::size_t changed = 0;
    bool listed = false;
    for (const auto* type : types) {
        using K = simulation::DistributorKind;
        const auto choice = kind == simulation::default_distributor_kind(*type->definition) ? formats::BrakeDistributor::inferred
                            : kind == K::vr483                                               ? formats::BrakeDistributor::vr483
                            : kind == K::vr292                                               ? formats::BrakeDistributor::vr292
                            : kind == K::evr305                                              ? formats::BrakeDistributor::evr305
                                                                                             : formats::BrakeDistributor::evr305_001;
        std::string error;
        bool added = false;
        changed += keep_distributor(*type, choice, added, error);
        listed = listed || added;
        if (!error.empty()) {
            message_ = error;
            return;
        }
    }
    const auto name = kind == simulation::DistributorKind::vr483    ? formats::BrakeDistributor::vr483
                      : kind == simulation::DistributorKind::vr292  ? formats::BrakeDistributor::vr292
                      : kind == simulation::DistributorKind::evr305 ? formats::BrakeDistributor::evr305
                                                                    : formats::BrakeDistributor::evr305_001;
    message_ = trf("distributor %s on %zu cars of %zu types, kept in MODS_OPENRTS/%s", formats::brake_distributor_name(name), changed, types.size(),
                   edits_mod().c_str());
    if (listed) message_ += std::string(" ") + tr("(the mod was added to openrts.ini)");
}

std::size_t TrainView::keep_distributor(const Car& chosen, const formats::BrakeDistributor distributor, bool& listed, std::string& error) {
    return keep_in_companion(
        chosen, [&](const std::string_view old) { return formats::set_override_distributor(old, distributor); },
        [&](formats::WagonDefinition& owned) {
            // Back to its type's: the file's, the stock rules' or inferred.
            owned.brakes.distributor = distributor == formats::BrakeDistributor::inferred ? owned.brakes.default_distributor : distributor;
            owned.brakes.distributor_in_companion = distributor != formats::BrakeDistributor::inferred;
        },
        listed, error);
}

void TrainView::choose_sensor418(const Car& chosen, const std::optional<bool> fitted) {
    if (install_root_.empty()) {
        message_ = tr("no installation to keep the mod in");
        return;
    }
    bool listed = false;
    std::string error;
    const auto changed = keep_in_companion(
        chosen, [&](const std::string_view old) { return formats::set_override_sensor418(old, fitted); },
        [&](formats::WagonDefinition& owned) { owned.brakes.sensor418 = fitted; }, listed, error);
    if (!error.empty()) {
        message_ = error;
        return;
    }
    message_ = trf(fitted.value_or(true) ? "%s: the 418 fitted on %zu cars, kept in MODS_OPENRTS/%s" : "%s: the 418 taken off %zu cars, kept in MODS_OPENRTS/%s",
                   chosen.file.c_str(), changed, edits_mod().c_str());
    if (listed) message_ += std::string(" ") + tr("(the mod was added to openrts.ini)");
}

std::size_t TrainView::keep_in_companion(const Car& chosen, const std::function<std::string(std::string_view)>& edit,
                                         const std::function<void(formats::WagonDefinition&)>& apply, bool& listed, std::string& error) {
    // The edits mod's companion of the car's file, its other entries kept.
    const auto virtual_file = formats::wagon_override_path(chosen.folder, chosen.file, chosen.engine).str();
    const auto mod = edits_mod();
    const auto file = mod_file(install_root_, mod, virtual_file);
    std::string old;
    {
        std::ifstream in(file, std::ios::binary);
        if (in) {
            old.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        } else if (const auto path = core::VirtualPath::parse(virtual_file); path && vfs_) {
            // Not in the mod yet: from the one in effect (another mod's, a
            // pack's), so its other lines stay.
            if (const auto text = vfs_->read(*path)) old = *text;
        }
    }
    const auto text = edit(old);
    std::error_code io_error;
    if (text.empty()) {
        std::filesystem::remove(file, io_error);
    } else {
        std::filesystem::create_directories(file.parent_path(), io_error);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) {
            error = trf("could not write %s", utf8_path(file).c_str());
            return 0;
        }
    }
    listed = list_mod(install_root_, mod);
    remember("inspector_mod", mod);
    // Every car of this type, in every train, at once (a mod listed now is
    // mounted from the next start; its file is read then).
    const auto same = [&](const Car& car) {
        return car.engine == chosen.engine && core::fold_case(car.folder) == core::fold_case(chosen.folder) &&
               core::fold_case(car.file) == core::fold_case(chosen.file);
    };
    std::size_t changed = 0;
    for (auto& unit : units_) {
        for (const auto& car : unit.cars) {
            if (!car.definition || !same(car)) continue;
            for (auto& owned : stock_) {
                if (owned.get() != car.definition) continue;
                apply(*owned);
                ++changed;
                break;
            }
        }
    }
    return changed;
}

void TrainView::do_car_menu_item(const CarMenu& menu, const int id) {
    using Flags = simulation::Train::CarFlags;
    auto* unit = find_unit(menu.train);
    if (!unit || menu.car >= unit->train->cars().size()) return;
    auto& train = *unit->train;
    const auto unit_index = static_cast<std::size_t>(unit - units_.data());
    // RTS's sound triggers for the hands' work (0x463F84: 80 air escaping,
    // 81 it stops, 82 / 83 a hose parted / joined, 84 / 85 the EP cable,
    // 86 / 87 an end cock shut / opened, 59 / 62 the coupler freed / held
    // open, 92 / 93 the release valve opened / shut).
    const auto trigger = [&](const std::size_t car, const std::uint32_t sound) {
        if (car < unit->cars.size()) sounds_of(unit->cars[car]).triggers.push_back(sound);
    };
    const auto& cars = train.cars();
    if (!menu.coupling) {
        const auto i = menu.car;
        switch (id) {
        case 1: train.set_car_flags(i, Flags::chocks, simulation::chock_front, false); break;
        case 2: train.set_car_flags(i, Flags::chocks, simulation::chock_front, true); break;
        case 3: train.set_car_flags(i, Flags::chocks, simulation::chock_rear, false); break;
        case 4: train.set_car_flags(i, Flags::chocks, simulation::chock_rear, true); break;
        case 5: train.set_handbrake(i, 0.0f); break;
        case 6: train.set_handbrake(i, 1.0f); break;
        case 7: train.set_car_flags(i, Flags::valves, simulation::valve_emergency, false); break;
        case 8: { // Cargo information (0x502680 -> 0x50BC20: each cargo's mass, then the car's)
            if (i >= unit->cars.size()) break;
            const auto& c = unit->cars[i];
            std::string text = trf("Car %zu (%s):", i + 1, c.definition->name.c_str());
            for (const auto& f : c.freight) {
                if (f.mass <= 0.0f && f.cargo_type.empty()) continue;
                const std::string what = f.cargo_type.empty() ? tr("cargo") : f.cargo_type;
                text += "\n" + (f.volume > 0.0f ? trf("%s: %.1f t, %.1f m3", what.c_str(), f.mass * 0.001f, f.volume)
                                                 : trf("%s: %.1f t", what.c_str(), f.mass * 0.001f));
            }
            // And what pickups loaded (cargo_view.hpp).
            if (c.cargo && cargo_catalog_) {
                for (const auto& load : c.cargo->loads()) {
                    std::string what;
                    if (!load.object.empty()) {
                        const auto* object = cargo_catalog_->object(load.object);
                        what = object ? object->name : load.object;
                        if (load.count > 1) what += " x" + std::to_string(load.count);
                    } else if (const auto* kind = cargo_catalog_->kinds.find(load.cargo)) {
                        what = cargo_catalog_->name(*kind);
                    }
                    text += "\n" + (load.object.empty() ? trf("%s: %.1f t, %.1f m3", what.c_str(), load.mass * 0.001f, load.volume)
                                                         : trf("%s: %.1f t", what.c_str(), load.mass * 0.001f));
                }
            }
            // How full (RTS's "Cargo: %0.02ft, used %0.02f of %0.02f volume"):
            // the percent, the load's mass, its volume of the room.
            if (c.cargo && c.cargo->loadable()) {
                text += "\n" + trf("Loaded: %.0f %%, %.2f t, %.2f of %.2f m3", c.cargo->fill_percent(), c.cargo->load_mass() * 0.001f,
                                    c.cargo->bulk_volume(), c.cargo->room());
            }
            text += "\n" + trf("Total: %.1f t", c.definition->mass * 0.001f);
            const auto& state = train.cars()[i];
            if (!state.cargo_id.empty() || state.cargo_mass > 0.0f) {
                float capacity = 0.0f;
                if (cargo_ && cargo_->ready() && state.definition) {
                    if (const auto* wagon = cargo_->catalog().wagon_for(state.definition->file.filename().string())) {
                        if (const auto* type = cargo_->catalog().cargo(state.cargo_id)) {
                            capacity = formats::cargo_capacity(*wagon, *type, state.definition->width, state.definition->height,
                                                               state.definition->length);
                        }
                    }
                }
                const std::string what = state.cargo_id.empty() ? tr("cargo") : state.cargo_id;
                text += "\n" + (capacity > 0.0f
                                    ? trf("%s: %.1f t of %.1f t", what.c_str(), state.cargo_mass * 0.001f, capacity * 0.001f)
                                    : trf("%s: %.1f t", what.c_str(), state.cargo_mass * 0.001f));
                text += "\n" + trf("With cargo: %.1f t", (c.definition->mass + state.cargo_mass) * 0.001f);
            }
            cargo_text_ = std::move(text);
            cargo_time_ = 30.0f;
            break;
        }
        case 11:
            train.set_car_flags(i, Flags::valves, simulation::valve_release, true);
            trigger(i, 92);
            break;
        case 12:
            train.set_car_flags(i, Flags::valves, simulation::valve_release, false);
            trigger(i, 93);
            break;
        case 43: { // this bogie's brake shoes: cast iron -> composite -> wood -> cast iron
            auto shoes = cars[i].shoes;
            auto& shoe = shoes[menu.front != cars[i].flipped ? 0 : 1];
            shoe = shoe == formats::BrakeShoe::cast_iron   ? formats::BrakeShoe::composite
                   : shoe == formats::BrakeShoe::composite ? formats::BrakeShoe::wood
                                                           : formats::BrakeShoe::cast_iron;
            train.set_brake_shoes(i, shoes);
            message_ = trf(shoe == formats::BrakeShoe::composite ? "car %zu: composite brake shoes on this bogie"
                           : shoe == formats::BrakeShoe::wood    ? "car %zu: wooden brake shoes on this bogie"
                                                                 : "car %zu: cast-iron brake shoes on this bogie",
                           i + 1);
            break;
        }
        case 44: // new shoes of the same kind on this bogie
            train.replace_brake_shoes(i, menu.front != cars[i].flipped ? 0 : 1);
            message_ = trf("car %zu: new brake shoes on this bogie", i + 1);
            break;
        case 47: // this bogie's wheel sets changed: no flat
            train.replace_wheelsets(i, menu.front != cars[i].flipped ? 0 : 1);
            message_ = trf("car %zu: new wheel sets under this bogie", i + 1);
            break;
        case 48: { // every bogie's with a flat
            std::size_t changed = 0;
            for (std::size_t k = 0; k < cars.size(); ++k) {
                for (std::size_t b = 0; b < 2; ++b) {
                    if (cars[k].flat[b] < 0.1f) continue;
                    train.replace_wheelsets(k, b);
                    ++changed;
                }
            }
            message_ = trf("new wheel sets under %zu bogies", changed);
            break;
        }
        case 45: { // new shoes of their own kind on every braked car of the train
            std::size_t fitted = 0;
            for (std::size_t k = 0; k < cars.size(); ++k) {
                if (!cars[k].definition || cars[k].definition->brakes.max_brake_force <= 0.0f) continue;
                train.replace_brake_shoes(k, 0);
                train.replace_brake_shoes(k, 1);
                ++fitted;
            }
            message_ = trf("new brake shoes on %zu cars", fitted);
            break;
        }
        case 46: { // this bogie's kind of shoes on every braked car of the train
            const auto kind = train.brake_shoe(i, menu.front != cars[i].flipped ? 0 : 1);
            std::size_t fitted = 0;
            for (std::size_t k = 0; k < cars.size(); ++k) {
                if (!cars[k].definition || cars[k].definition->brakes.max_brake_force <= 0.0f) continue;
                train.set_brake_shoes(k, {kind, kind});
                ++fitted;
            }
            message_ = trf(kind == formats::BrakeShoe::composite ? "composite brake shoes on %zu cars"
                           : kind == formats::BrakeShoe::wood    ? "wooden brake shoes on %zu cars"
                           : kind == formats::BrakeShoe::disc    ? "disc brakes on %zu cars"
                                                                 : "cast-iron brake shoes on %zu cars",
                           fitted);
            break;
        }
        case 53: // a freight car's shoes under the auto mode
            message_ = trf("car %zu: composite shoes on every freight car while the auto mode 265А-1 is on (brake settings)", i + 1);
            break;
        case 54: { // the auto mode's load and its ТЦ at full service
            const auto load = simulation::effective_load(cars[i].distributor.load, cars[i].definition->mass);
            const float u = load == simulation::DistributorLoad::empty ? 0.0f
                            : load == simulation::DistributorLoad::medium ? 0.5f
                                                                          : 1.0f;
            message_ = trf("car %zu: auto mode 265: the 483's %s mode, load %.0f %%, ТЦ at full service %.3f MPa", i + 1,
                           load == simulation::DistributorLoad::empty ? "empty" : load == simulation::DistributorLoad::medium ? "medium" : "loaded",
                           u * 100.0f,
                           simulation::distributor_full_cylinder(simulation::DistributorKind::vr483, load) * 0.0980665f);
            break;
        }
        case 40: { // the 483's load mode: empty -> medium -> loaded -> empty
            auto modes = cars[i].distributor;
            const auto load = simulation::effective_load(modes.load, cars[i].definition->mass);
            modes.load = load == simulation::DistributorLoad::empty    ? simulation::DistributorLoad::medium
                         : load == simulation::DistributorLoad::medium ? simulation::DistributorLoad::loaded
                                                                       : simulation::DistributorLoad::empty;
            train.set_distributor_modes(i, modes);
            message_ = trf(modes.load == simulation::DistributorLoad::empty    ? "car %zu: distributor in empty mode"
                           : modes.load == simulation::DistributorLoad::medium ? "car %zu: distributor in medium mode"
                                                                               : "car %zu: distributor in loaded mode",
                           i + 1);
            break;
        }
        case 41: { // the 483: flat <-> mountain
            auto modes = cars[i].distributor;
            modes.mountain = !modes.mountain;
            train.set_distributor_modes(i, modes);
            message_ = trf(modes.mountain ? "car %zu: distributor in mountain mode" : "car %zu: distributor in flat mode", i + 1);
            break;
        }
        case 49:   // the distributor of the car's type: 483 <-> 292 (with its type's ЭПТ, if any)
        case 51: { // its ЭПТ (a 292's): none -> 305-000 -> 305-001 -> none
            if (i >= unit->cars.size()) break;
            using K = simulation::DistributorKind;
            const auto& definition = *cars[i].definition;
            const auto now = simulation::distributor_kind(definition);
            const auto given = simulation::default_distributor_kind(definition);
            const auto next = id == 49 ? (now != K::vr483 ? K::vr483 : given != K::vr483 ? given : K::vr292)
                              : now == K::vr292   ? K::evr305
                              : now == K::evr305  ? K::evr305_001
                                                  : K::vr292;
            // The one its type gives (its file, the stock rules) needs no mod's word.
            const auto choice = next == simulation::default_distributor_kind(definition) ? formats::BrakeDistributor::inferred
                                : next == K::vr483                                         ? formats::BrakeDistributor::vr483
                                : next == K::vr292                                         ? formats::BrakeDistributor::vr292
                                : next == K::evr305                                        ? formats::BrakeDistributor::evr305
                                                                                           : formats::BrakeDistributor::evr305_001;
            choose_distributor(unit->cars[i], choice);
            break;
        }
        case 50: { // this car's distributor on every car of the train (not the locomotives)
            if (i < unit->cars.size()) choose_distributor_for_train(*unit, unit->cars[i]);
            break;
        }
        case 52: { // a locomotive's 418: fitted (as its 483 gives) <-> taken off
            if (i >= unit->cars.size()) break;
            const auto& definition = *cars[i].definition;
            if (simulation::distributor_kind(definition) != simulation::DistributorKind::vr483) {
                message_ = tr("the 418 needs the distributor 483: switch it first");
                break;
            }
            choose_sensor418(unit->cars[i], definition.brakes.sensor418.value_or(true) ? std::optional<bool>(false) : std::nullopt);
            break;
        }
        case 42: { // the 292's plug: К -> Д -> УВ -> К
            auto modes = cars[i].distributor;
            modes.plug = modes.plug == simulation::DistributorPlug::short_train ? simulation::DistributorPlug::long_train
                         : modes.plug == simulation::DistributorPlug::long_train ? simulation::DistributorPlug::no_accelerator
                                                                                 : simulation::DistributorPlug::short_train;
            train.set_distributor_modes(i, modes);
            message_ = trf(modes.plug == simulation::DistributorPlug::short_train  ? "car %zu: distributor plug at К (short train)"
                           : modes.plug == simulation::DistributorPlug::long_train ? "car %zu: distributor plug at Д (long train)"
                                                                                   : "car %zu: distributor plug at УВ (accelerator off)",
                           i + 1);
            break;
        }
        default: break;
        }
        return;
    }
    // The joint: the car ahead of it (its rear end) and the one behind (its front end).
    std::optional<std::size_t> ahead, behind;
    if (menu.front) {
        behind = menu.car;
        if (menu.car > 0) ahead = menu.car - 1;
    } else {
        ahead = menu.car;
        if (menu.car + 1 < cars.size()) behind = menu.car + 1;
    }
    const auto both = ahead && behind;
    // The joint's flags as the server changes them for the trains it runs.
    const auto joint = [&] { (void)simulation::apply_joint_item(train, menu.car, menu.front, id); };
    switch (id) {
    case 1: // Uncouple (RTS 0x469858: the cocks as they are, the couplers not held open; here held open till the parts are 2 m apart)
        if (!both) break;
        if (std::abs(train.speed()) > 0.1) {
            message_ = tr("stop the train to uncouple");
            break;
        }
        if (!ask_cut(unit_index, *behind, false, true)) split(unit_index, *behind, false, true);
        message_ = structure_by_server() ? trf("uncoupling before car %zu: asked of the server", static_cast<std::size_t>(*behind + 1))
                                         : trf("uncoupled before car %zu", static_cast<std::size_t>(*behind + 1));
        break;
    case 2: { // Disconnect train pipe: air escapes where a cock is open
        if (!both) break;
        const bool ahead_open = !(cars[*ahead].pipe_ends & simulation::pipe_cock_rear);
        const bool behind_open = !(cars[*behind].pipe_ends & simulation::pipe_cock_front);
        joint();
        trigger(*ahead, 82);
        trigger(*behind, 82);
        if (ahead_open) trigger(*ahead, 80);
        if (behind_open) trigger(*behind, 80);
        break;
    }
    case 3:
        if (!both) break;
        joint();
        for (const auto c : {*ahead, *behind}) {
            trigger(c, 83);
            trigger(c, 81);
        }
        break;
    case 4:
        if (!both) break;
        joint();
        trigger(*ahead, 82);
        trigger(*behind, 82);
        break;
    case 5:
        if (!both) break;
        joint();
        trigger(*ahead, 83);
        trigger(*behind, 83);
        break;
    case 6:
        if (!both) break;
        joint();
        trigger(*ahead, 84);
        trigger(*behind, 84);
        break;
    case 7:
        if (!both) break;
        joint();
        trigger(*ahead, 85);
        trigger(*behind, 85);
        break;
    case 8: // Close end valve(s)
        joint();
        for (const auto& c : {ahead, behind}) {
            if (!c) continue;
            trigger(*c, 86);
            trigger(*c, 81);
        }
        break;
    case 9: { // Open end valve(s): air escapes from a parted hose or a free end
        const bool ahead_free = ahead && (!behind || (cars[*ahead].pipe_ends & simulation::pipe_hose_rear));
        const bool behind_free = behind && (!ahead || (cars[*behind].pipe_ends & simulation::pipe_hose_front));
        joint();
        if (ahead) {
            trigger(*ahead, 87);
            if (ahead_free) trigger(*ahead, 80);
        }
        if (behind) {
            trigger(*behind, 87);
            if (behind_free) trigger(*behind, 80);
        }
        break;
    }
    case 10: // Connect SME-cable (89), then the multiple-unit groups again
    case 11: // Disconnect SME-cable (88)
    case 12: // Connect high-voltage bus (91)
    case 13: { // Disconnect high-voltage bus (90)
        if (!both) break;
        const bool hv = id >= 12;
        const bool connect = id == 10 || id == 12;
        joint();
        const std::uint32_t sound = hv ? (connect ? 91u : 90u) : (connect ? 89u : 88u);
        trigger(*ahead, sound);
        trigger(*behind, sound);
        message_ = connect ? (hv ? tr("high-voltage bus connected") : tr("SME cable connected"))
                           : (hv ? tr("high-voltage bus disconnected") : tr("SME cable disconnected"));
        break;
    }
    case 17: // Fix coupling (0x463F84: 120 s, one at a time)
        if (both) break;
        if (repair_) {
            message_ = repair_->train == menu.train && repair_->car == menu.car ? tr("the coupling is being fixed")
                                                                                : tr("another coupling is being fixed");
            break;
        }
        repair_ = Repair{.train = menu.train, .car = menu.car, .front = menu.front, .left = 120.0f};
        message_ = tr("fixing the coupling: 2 minutes");
        break;
    case 14: // Unlock coupling: ready to couple again
    case 15: { // Lock coupling opened: it only pushes
        const bool open = id == 15;
        // His own choice now: not closed by itself (step_parted).
        std::erase_if(parted_, [&](const PartedJoint& p) {
            return (ahead && (p.ahead == unit->cars[*ahead].key || p.behind == unit->cars[*ahead].key))
                || (behind && (p.ahead == unit->cars[*behind].key || p.behind == unit->cars[*behind].key));
        });
        joint();
        if (ahead) trigger(*ahead, open ? 62 : 59);
        if (behind) trigger(*behind, open ? 62 : 59);
        break;
    }
    case 16: // Couple to the train standing at this free end (0x469ED8)
        if (both) break;
        couple_standing(unit_index, menu.car, menu.front);
        break;
    case 18: { // openRTS: the end cock opened for 10 s (the pipe's continuity check), then shut (step_end_cock_tests)
        if (both) break;
        do_car_menu_item(menu, 9);
        std::erase_if(end_cock_tests_, [&](const EndCockTest& t) { return t.train == menu.train && t.car == menu.car && t.front == menu.front; });
        end_cock_tests_.push_back({.train = menu.train, .car = menu.car, .front = menu.front, .left = end_cock_test_time});
        message_ = tr("the end cock is open for 10 s");
        break;
    }
    default: break;
    }
}

void TrainView::start_end_cock_test(const std::uint64_t train, const std::size_t car, const bool front) {
    CarMenu menu;
    menu.coupling = true;
    menu.train = train;
    menu.car = car;
    menu.front = front;
    menu.remote = true;
    do_car_menu_item(menu, 18);
    // For the others, as the car menu's item.
    if (network_game_) car_actions_.push_back({.train = train, .car = car, .coupling = true, .front = front, .item = 18});
}

// The Train window's continuity check from the cab (testers 2026-12-04: "it
// is to be started from the cab", as the car inspector at the tail does it
// while the driver watches the gauges): the end cock at the train's tail, the
// end away from the cab driven, opened for 7 s and shut again. Nothing
// forces an emergency: the wagons brake as the pipe falls at each.
void TrainView::draw_end_cock_test(const simulation::Train& train, const std::size_t driven) {
    const auto& cars = train.cars();
    if (cars.empty()) return;
    const std::size_t last = cars.size() - 1;
    // The cab at the train's rear (pushing, or driven from that end): its
    // tail is the first car's front.
    const bool tail_front = driven != SIZE_MAX && driven > last / 2;
    const std::size_t car = tail_front ? 0 : last;
    const auto* test = [&]() -> const EndCockTest* {
        for (const auto& t : end_cock_tests_)
            if (t.train == train.id() && t.car == car && t.front == tail_front) return &t;
        return nullptr;
    }();
    if (test) {
        ImGui::TextUnformatted(trf("The tail end cock is open for the continuity check: %.0f s more", (std::max)(test->left, 0.0f)).c_str());
    } else if (cars[car].pipe_ends & (tail_front ? simulation::pipe_cock_front : simulation::pipe_cock_rear)) {
        if (ImGui::Button(tr("Pipe continuity check (the car inspector): open the tail car's end cock for 10 s"))) start_end_cock_test(train.id(), car, tail_front);
    } else {
        ImGui::TextDisabled("%s", tr("The tail car's end cock is open (shut it there or from its car menu)"));
    }
}

void TrainView::step_end_cock_tests(const float elapsed) {
    for (auto& t : end_cock_tests_) t.left -= elapsed;
    // Shut by itself: as the menu's "Close end valve" (its sound too),
    // here and at every other player (each counts its own seconds).
    std::vector<EndCockTest> due;
    std::erase_if(end_cock_tests_, [&](const EndCockTest& t) {
        if (t.left > 0.0f) return false;
        due.push_back(t);
        return true;
    });
    for (const auto& t : due) {
        const auto* unit = find_unit(t.train);
        if (!unit || t.car >= unit->train->cars().size()) continue;
        const auto& car = unit->train->cars()[t.car];
        if (car.pipe_ends & (t.front ? simulation::pipe_cock_front : simulation::pipe_cock_rear)) continue; // shut by hand already
        CarMenu menu;
        menu.coupling = true;
        menu.train = t.train;
        menu.car = t.car;
        menu.front = t.front;
        menu.remote = true;
        do_car_menu_item(menu, 8);
        message_ = tr("the end cock is shut again");
    }
}

bool TrainView::couple_standing(const std::size_t unit_index, const std::size_t car, const bool front, const bool keep_this_train) {
    if (unit_index >= units_.size()) return false;
    using Flags = simulation::Train::CarFlags;
    auto& train = *units_[unit_index].train;
    std::vector<simulation::Train*> trains;
    for (const auto& u : units_) trains.push_back(u.train.get());
    const auto contact = simulation::end_contact(train, front, trains, 5.0);
    if (!contact) {
        message_ = tr("no train stands at this end");
        return false;
    }
    auto* other = contact->other;
    if (std::abs(train.speed()) > 0.01 || std::abs(other->speed()) > 0.01) {
        message_ = tr("both trains must stand to couple");
        return false;
    }
    // The couplers at the joint are no longer held open.
    train.set_car_flags(car, Flags::coupler_open, front ? simulation::coupler_open_front : simulation::coupler_open_rear, false);
    const auto other_car = contact->other_front ? std::size_t{0} : other->cars().size() - 1;
    other->set_car_flags(other_car, Flags::coupler_open,
                         contact->other_front ? simulation::coupler_open_front : simulation::coupler_open_rear, false);
    // The earlier unit survives (the driven train keeps its place).
    const auto other_unit = static_cast<std::size_t>(
        std::find_if(units_.begin(), units_.end(), [&](const Unit& u) { return u.train.get() == other; }) - units_.begin());
    if (other_unit < units_.size() && units_[other_unit].remote && units_[unit_index].remote) return false;
    if (structure_by_server()) {
        // The server's to make: ours asks (the couplers closed already).
        if (units_[unit_index].remote) ask_coupling(*other, train, contact->other_front, front);
        else ask_coupling(train, *other, front, contact->other_front);
        message_ = tr("coupling: asked of the server");
        return false;
    }
    // Ours takes another client's train in (RTS: its own train always
    // takes the other); else the earlier unit survives.
    const bool keep_this = other_unit < units_.size() && units_[other_unit].remote ? true
                         : units_[unit_index].remote                             ? false
                         : keep_this_train                                       ? true
                                                                                 : unit_index < other_unit;
    auto* survivor = keep_this ? &train : other;
    auto* absorbed = keep_this ? other : &train;
    const bool survivor_front = keep_this ? front : contact->other_front;
    const bool absorbed_front = keep_this ? contact->other_front : front;
    if (!survivor->couple(*absorbed, survivor_front, absorbed_front, (std::max)(contact->gap, 0.0))) return false;
    const auto merged = merge_units(survivor, absorbed, survivor_front, absorbed_front == survivor_front);
    if (merged >= units_.size()) return false;
    message_ = trf("coupled: %zu cars; the hoses and cocks by hand (the car menu at the joint)", units_[merged].cars.size());
    return true;
}

void TrainView::draw_car_menu() {
#ifdef OPENRTS_HAS_IMGUI
    if (!car_menu_) return;
    const auto items = car_menu_items(*car_menu_);
    if (items.empty()) {
        car_menu_.reset();
        return;
    }
    auto& menu = *car_menu_;
    const int count = static_cast<int>(items.size());
    menu.highlight = std::clamp(menu.highlight, 0, count - 1);
    // The keys as RTS reads them while its menu is up: the arrows move,
    // Enter picks, Esc closes (the menu key too, in update()).
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) menu.highlight = (menu.highlight + count - 1) % count;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) menu.highlight = (menu.highlight + 1) % count;
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
        car_menu_choice_ = items[static_cast<std::size_t>(menu.highlight)].id;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        car_menu_.reset();
        car_menu_choice_.reset();
        return;
    }
    const auto display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2{display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, ImVec2{0.5f, 0.5f});
    hud::push_window_style();
    ImGui::SetNextWindowBgAlpha(0.0f);
    if (ImGui::Begin("###car_menu", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
                         | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove
                         | ImGuiWindowFlags_NoBackground)) {
        hud::push_window_font();
        hud::plate(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), ImGui::GetWindowSize());
        hud::heading(menu.coupling ? tr("Coupling") : tr("Bogie"), 22.0f);
        ImGui::Separator();
        const auto* unit = find_unit(menu.train);
        if (unit) {
            const auto n = unit->train->cars().size();
            const auto number = menu.car + 1;
            if (menu.coupling) {
                if (menu.front && menu.car > 0) {
                    ImGui::TextDisabled("%s", trf("between cars %zu and %zu", number - 1, number).c_str());
                } else if (!menu.front && menu.car + 1 < n) {
                    ImGui::TextDisabled("%s", trf("between cars %zu and %zu", number, number + 1).c_str());
                } else {
                    ImGui::TextDisabled("%s", trf(menu.front ? "car %zu, front end" : "car %zu, rear end", number).c_str());
                }
            } else {
                ImGui::TextDisabled("%s", trf(menu.front ? "car %zu, front bogie" : "car %zu, rear bogie", number).c_str());
            }
        }
        for (int k = 0; k < count; ++k) {
            const auto& item = items[static_cast<std::size_t>(k)];
            std::string label = tr(item.label);
            // The coupling's repair: the time it still takes (testers 2026-12-22: "how long is it?").
            if (item.id == 17 && repair_ && repair_->train == menu.train && repair_->car == menu.car) {
                const int left = static_cast<int>(std::ceil((std::max)(repair_->left, 0.0f)));
                char time[16];
                std::snprintf(time, sizeof time, " %d:%02d", left / 60, left % 60);
                label += time;
            }
            // The id stays while the label's time changes.
            label += "###car_item" + std::to_string(item.id);
            if (ImGui::Selectable(label.c_str(), k == menu.highlight)) car_menu_choice_ = item.id;
            if (ImGui::IsItemHovered()) menu.highlight = k;
        }
        ImGui::Separator();
        ImGui::TextDisabled("%s", trf("%s or Esc: close", car_menu_key_name()).c_str());
        hud::pop_window_font();
    }
    ImGui::End();
    hud::pop_window_style();
#endif
}

void TrainView::collect_cab_labels(std::vector<WorldLabel>& labels, const glm::vec3& eye, const bool all) const {
    // The door under the mouse, in the cab or outside.
    if (door_hover_)
        labels.push_back({.position = door_hover_->at, .text = door_hover_->text, .colour = 0xff40ffffu, .occludable = false,
                          .key = std::size_t{0xD002} << 40, .hint = true});
    const auto* cab = engineer_cab();
    if (!viewing_inside() || !cab || units_.empty() || engineer_car_ >= units_.front().cars.size()) return;
    if (!all && !hovered_) return;
    const auto body = body_pose(units_.front(), engineer_car_, false);
    if (!body) return;
    // Where the cab was drawn with the camera the labels are projected with.
    const glm::mat4 to_scene = cab_to_scene_ ? *cab_to_scene_ : body->transform * cab->placement();
    const auto& sd = cab->description();
    // A helper: the engineer's cab as it came (interior_output), else the DLLs here.
    const auto* out = interior_output(engineer_car_);
    constexpr float range = 2.6f;
    struct Item {
        glm::vec3 at;
        std::string text;
        float facing;
        bool control;
        std::size_t index; // in sd.switches or sd.displays
    };
    std::vector<Item> items;
    auto add = [&](const std::optional<glm::vec3>& local, std::string text, const bool control, const std::size_t index) {
        if (!local || text.empty()) return;
        const bool under_mouse = hovered_ && hovered_->control == control && hovered_->index == index;
        if (!all && !under_mouse) return;
        const glm::vec3 at = glm::vec3(to_scene * glm::vec4(*local, 1.0f));
        const glm::vec3 to = at - eye;
        const float distance = glm::length(to);
        if (!under_mouse && (distance > range || distance < 0.05f)) return;
        const float facing = distance > 1e-4f ? glm::dot(to / distance, look_) : 1.0f;
        if (!under_mouse && facing < 0.35f) return;
        items.push_back({at, std::move(text), facing, control, index});
    };
    for (std::size_t i = 0; i < sd.switches.size(); ++i) {
        const auto& s = sd.switches[i];
        std::string text = s.hint.empty() ? s.name : s.hint;
        while (!text.empty() && text.back() == ' ') text.pop_back();
        if (!s.keys.empty()) {
            text += "  [";
            for (std::size_t k = 0; k < s.keys.size(); ++k) text += (k ? " " : "") + s.keys[k];
            text += "]";
        }
        add(cab->control_label_point(i), std::move(text), true, i);
    }
    for (std::size_t i = 0; i < sd.displays.size(); ++i) {
        std::string text = sd.displays[i].hint;
        while (!text.empty() && text.back() == ' ') text.pop_back();
        add(cab->display_label_point(i), std::move(text), false, i);
    }
    // The one under the mouse, else the one looked at most directly, stands
    // out with its position.
    std::size_t focus = items.size();
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (hovered_ && hovered_->control == items[i].control && hovered_->index == items[i].index) {
            focus = i;
            break;
        }
        if (!hovered_ && items[i].facing > 0.985f && (focus == items.size() || items[i].facing > items[focus].facing)) focus = i;
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto& item = items[i];
        std::uint32_t colour = item.control ? 0xd0a0f0ffu : 0xb0f0e0b0u; // 0xAABBGGRR
        if (i == focus) {
            colour = 0xff40ffffu;
            if (item.control && out) {
                const auto& s = sd.switches[item.index];
                if (s.id < out->switches.size()) {
                    const auto state = out->switches[s.id].set_state;
                    const bool key = (s.flags & formats::cab_key) != 0;
                    if (key && state == 0) {
                        item.text += std::string("  — ") + tr("the key is out");
                    } else {
                        const auto index = key ? state - 1 : state;
                        if (index < s.state_hints.size() && !s.state_hints[index].empty()) {
                            item.text += "  — " + s.state_hints[index];
                        } else {
                            item.text += "  " + std::to_string(index) + "/" + std::to_string(s.num_states > 0 ? s.num_states - 1 : 0);
                        }
                    }
                }
            }
        }
        const std::size_t key = (std::size_t{0xCAB} << 40) ^ (item.control ? std::size_t{1} << 32 : 0) ^ item.index;
        labels.push_back({.position = item.at, .text = std::move(item.text), .colour = colour, .occludable = false, .key = key,
                          .hint = true});
    }
}

// Pantographs (RTS: AnimParts with a pantograph number, 0x5031D8): a DLL
// engine's come from Wagon::PantoRaised; an electric engine without a DLL
// raises the rear one (by the direction it runs) while its train is driven
// or runs under a role. They move over 2.5 s between the first and the last
// frame of the shape's animation.
// The signals and speed limits ahead as RTS gives them to the DLLs
// (SpeedLimit, ALSN, Cabin::Signal): the next signal the train obeys, the
// track's limit and the next post.
const TrainView::SignalUnits* TrainView::signal_units() {
    if (!signal_units_.valid()) {
        const auto* network = units_.empty() || !units_.front().train ? nullptr : units_.front().train->network();
        if (!network) return nullptr;
        signal_units_ = std::async(std::launch::async, [vfs = vfs_, route = route_, network]() {
                            const core::LoadSlot load_slot; // the loading threads' budget
                            // A throw: no units (the КЛУБ goes without its map).
                            return core::guarded_job(
                                [&] {
                                    auto units = std::make_shared<SignalUnits>();
                                    units->database = formats::load_route_database(*vfs, route);
                                    units->item_unit = simulation::signal_units_by_item(*network, units->database);
                                    return std::shared_ptr<const SignalUnits>(std::move(units));
                                },
                                [](const std::string&) { return std::shared_ptr<const SignalUnits>(); });
                        }).share();
    }
    if (signal_units_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
    return signal_units_.get().get();
}

const simulation::ElectronicMap* TrainView::electronic_map() {
    if (!electronic_map_.valid()) {
        const auto* network = units_.empty() || !units_.front().train ? nullptr : units_.front().train->network();
        if (!network || !signals_ || !signal_units()) return nullptr;
        // The train signals (a NORMAL head, placed): one place each.
        const auto* units = signal_units();
        auto signals = simulation::map_signals(*signals_, units->item_unit, units->database);
        electronic_map_ = std::async(std::launch::async, [units = signal_units_.get(), network, signals = std::move(signals), vfs = vfs_,
                                                          route = route_.str()]() mutable {
                              const core::LoadSlot load_slot; // the loading threads' budget
                              const auto started = std::chrono::steady_clock::now();
                              // A throw: no map (the КЛУБ without it, as on a route without signals).
                              auto map = core::guarded_job(
                                  [&] {
                                      auto made = std::make_shared<simulation::ElectronicMap>(*network, units->database, std::move(signals));
                                      // The route's ЭК corrections (GLOBAL/OPENRTS/EK/<route>.json5).
                                      if (vfs)
                                          for (const auto& line : simulation::load_ek_corrections(*made, *vfs, route))
                                              std::cout << trf("КЛУБ electronic map: %s", line.c_str()) << std::endl;
                                      return std::shared_ptr<const simulation::ElectronicMap>(std::move(made));
                                  },
                                  [](const std::string&) { return std::shared_ptr<const simulation::ElectronicMap>(); });
                              if (!map) return map;
                              const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
                              std::cout << trf("КЛУБ electronic map: %zu station tracks, %zu station route ways (the table's %zu routes), %lld ms",
                                               map->tracks().size(), map->routes().size(), map->table_routes(), static_cast<long long>(ms))
                                        << std::endl;
                              return map;
                          }).share();
    }
    if (electronic_map_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
    return electronic_map_.get().get();
}

namespace {

[[nodiscard]] std::string utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] std::tm local_now() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    return local;
}

} // namespace

// The engine's LocomotiveSeries (RTS's ENG +386, the tape's name), else its file.
[[nodiscard]] std::string series_of(const formats::WagonDefinition* definition, const std::string& file) {
    if (definition && definition->engine && !definition->engine->series.empty()) return definition->engine->series;
    return file;
}

std::string TrainView::car_label(const Car& car) const {
    std::string name = series_of(car.definition, car.file);
    char number[32];
    std::snprintf(number, sizeof number, "[%04u-%04u-%04u]", car.number >> 18, (car.number >> 10) & 0xFFu, car.number & 0x3FFu);
    return name + number;
}

std::string TrainView::driven_name() const {
    const auto car = driven_car();
    if (car == SIZE_MAX || !units_.front().train) return {};
    const auto& driven = units_.front().cars[car];
    if (driven.definition && !driven.definition->display_name.empty()) return driven.definition->display_name;
    return driven.file;
}

std::string TrainView::describe_train(const std::uint64_t id) const {
    for (const auto& unit : units_) {
        if (!unit.train || unit.train->id() != id) continue;
        std::ostringstream out;
        out << '"' << unit.name << '"';
        if (unit.activity_id) out << " (" << unit.activity_id->first << ' ' << unit.activity_id->second << ')';
        out << ", " << unit.cars.size() << " cars, " << std::fixed << std::setprecision(1) << std::abs(unit.train->speed()) << " m/s"
            << (unit.traffic ? ", traffic" : unit.role == Role::driven ? ", driven" : ", standing");
        return out.str();
    }
    return "train " + std::to_string(id) + " (not here)";
}

std::size_t TrainView::driven_car() const {
    if (units_.empty() || units_.front().role != Role::driven) return SIZE_MAX;
    const auto& unit = units_.front();
    if (legacy_ && legacy_->player() < unit.cars.size()) return legacy_->player();
    if (cab_car_ < unit.cars.size()) return cab_car_;
    if (native_ && native_car_ < unit.cars.size()) return native_car_;
    for (std::size_t i = 0; i < unit.cars.size(); ++i)
        if (unit.cars[i].definition && unit.cars[i].definition->engine) return i;
    return SIZE_MAX;
}

std::optional<std::pair<std::size_t, std::size_t>> TrainView::tape_car() const {
    if (!tape_car_key_) return std::nullopt;
    for (std::size_t u = 0; u < units_.size(); ++u)
        for (std::size_t i = 0; i < units_[u].cars.size(); ++i)
            if (units_[u].cars[i].key == tape_car_key_) return std::pair{u, i};
    return std::nullopt;
}

void TrainView::tape_key() {
    // RTS 0x414B40: Ctrl+Num5 stops a tape rolling (on whichever engine),
    // else starts one on the engine he drives.
    if (tape_.recording()) {
        stop_tape();
        return;
    }
    const auto car = driven_car();
    if (car == SIZE_MAX || !units_.front().cars[car].definition || !units_.front().cars[car].definition->engine) {
        message_ = tr("the tape records a locomotive: drive one first");
        return;
    }
    start_tape(0, car);
}

void TrainView::tape_which() {
    // RTS 0x414C10: Num5 names the engine while a tape rolls, else nothing.
    if (!tape_.recording()) return;
    if (const auto at = tape_car()) message_ = trf("the tape records %s", car_label(units_[at->first].cars[at->second]).c_str());
}

bool TrainView::start_tape(const std::size_t u, const std::size_t i) {
    if (u >= units_.size() || i >= units_[u].cars.size()) return false;
    const auto& car = units_[u].cars[i];
    const std::string series = series_of(car.definition, car.file);
    if (!tape_.start(user_data_directory() / "RTS_TAPES", series, local_now())) {
        message_ = trf("the tape cannot be written: %s", utf8(tape_.path()).c_str());
        tape_car_key_ = 0;
        return false;
    }
    tape_car_key_ = car.key;
    tape_signal_distance_ = 0.0f;
    open_brake_log();
    message_ = trf("tape rolling: %s, file %s", car_label(car).c_str(), utf8(tape_.path().filename()).c_str());
    std::fprintf(stderr, "%s\n", trf("tape: rolling on car %zu (%s) into %s", i + 1, car_label(car).c_str(), utf8(tape_.path()).c_str()).c_str());
    return true;
}

namespace {
std::string trim_key_text(std::string text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    const auto end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}
} // namespace

bool TrainView::cassette_recording() const noexcept {
    const auto state = cassette_recorder_.state();
    return state == simulation::CassetteRecorderState::recording ||
           state == simulation::CassetteRecorderState::flushing;
}

std::optional<std::pair<std::size_t, std::size_t>> TrainView::cassette_car() const {
    if (cassette_car_key_ == 0) return std::nullopt;
    for (std::size_t u = 0; u < units_.size(); ++u) {
        for (std::size_t i = 0; i < units_[u].cars.size(); ++i) {
            if (units_[u].cars[i].key == cassette_car_key_) return std::make_pair(u, i);
        }
    }
    return std::nullopt;
}

void TrainView::cassette_key() {
    const auto state = cassette_recorder_.state();
    if (state == simulation::CassetteRecorderState::recording ||
        state == simulation::CassetteRecorderState::flushing ||
        state == simulation::CassetteRecorderState::initializing) {
        cassette_inserted_ = false;
        stop_cassette();
        cassette_car_key_ = 0;
        cassette_last_error_.clear();
        say(tr("cassette extracted"));
        return;
    }
    if (cassette_inserted_) {
        cassette_inserted_ = false;
        cassette_car_key_ = 0;
        cassette_last_error_.clear();
        say(tr("cassette extracted"));
        return;
    }
    if (units_.empty()) {
        cassette_last_error_ = tr("no locomotive");
        say(tr("cassette: drive a locomotive first"));
        return;
    }
    const auto car_index = driven_car();
    if (car_index == SIZE_MAX) {
        cassette_last_error_ = tr("no locomotive");
        say(tr("cassette: drive a locomotive first"));
        return;
    }
    auto& unit = units_.front();
    auto& car = unit.cars[car_index];
    if (!car.definition || !car.definition->engine) {
        cassette_last_error_ = tr("no locomotive");
        say(tr("cassette: the driven car is not a locomotive"));
        return;
    }
    cassette_car_key_ = car.key;
    cassette_last_error_.clear();
    cassette_inserted_ = true;
    say(trf("cassette inserted into %s", car_label(car).c_str()));
    update_cassette();
}

bool TrainView::start_cassette(const std::size_t u, const std::size_t i) {
    if (u >= units_.size() || i >= units_[u].cars.size()) return false;
    const auto& car = units_[u].cars[i];
    if (!car.definition || !car.definition->engine) {
        cassette_last_error_ = tr("no locomotive");
        return false;
    }

    std::string key_text;
    if (const char* env = std::getenv("OPENRTS_CASSETTE_KEY"); env != nullptr && *env != '\0') {
        key_text = env;
    } else {
        const auto key_path = user_data_directory() / "cassette.key";
        std::ifstream key_file(key_path);
        if (!key_file) {
            cassette_last_error_ = tr("no key");
            message_ = trf("cassette: set OPENRTS_CASSETTE_KEY or put the key in %s", utf8(key_path).c_str());
            return false;
        }
        std::getline(key_file, key_text);
        key_text = trim_key_text(std::move(key_text));
        if (key_text.empty()) {
            cassette_last_error_ = tr("bad key");
            message_ = trf("cassette: %s is empty", utf8(key_path).c_str());
            return false;
        }
    }
    const auto key = formats::cassette_key_from_hex(key_text);
    if (!key) {
        cassette_last_error_ = tr("bad key");
        message_ = tr("cassette: the key must be 64 hex digits");
        return false;
    }

    formats::CassetteSession session = simulation::cassette_session_template();
    session.locomotive_series = series_of(car.definition, car.file);
    std::string number = "0000";
    const std::string label = car_label(car);
    if (const auto open = label.find('['); open != std::string::npos) {
        if (const auto close = label.find(']', open + 1); close != std::string::npos) {
            number = label.substr(open + 1, close - open - 1);
        }
    }
    session.locomotive_number = number;
    session.train_mass_t = units_[u].train ? units_[u].train->mass() / 1000.0 : 0.0;
    session.car_count = units_[u].train ? static_cast<std::uint32_t>(units_[u].train->cars().size()) : 0;
    const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr;
    if (out && out->has_engine) {
        session.tskbm_present = out->has_engine ? 1 : 0;
    }

    auto game_root = core::program_directory();
    if (const auto installation = core::find_installation_root(game_root)) game_root = *installation;
    const auto directory = game_root / "DTRE_TAPES";
    const auto now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char date[16]{};
    std::strftime(date, sizeof date, "%Y-%m-%d", &local);
    auto path = directory / formats::cassette_file_name(date, session.locomotive_series, session.locomotive_number);
    if (std::filesystem::exists(path)) {
        char suffix[16]{};
        std::strftime(suffix, sizeof suffix, "_%H%M%S", &local);
        path = directory / (path.stem().string() + suffix + path.extension().string());
    }

    std::string error;
    if (!cassette_recorder_.start(path, {}, session, *key, error)) {
        cassette_last_error_ = tr("start failed");
        message_ = trf("cassette: %s", error.c_str());
        cassette_inserted_ = false;
        cassette_car_key_ = 0;
        return false;
    }
    cassette_path_ = path;
    cassette_car_key_ = car.key;
    cassette_clock_s_ = 0.0;
    cassette_signal_due_s_ = 0.0;
    cassette_max_speed_kmh_ = 0.0;
    cassette_distance_m_ = 0.0;
    cassette_start_travelled_ = units_[u].train->cars()[i].travelled;
    cassette_last_error_.clear();
    message_ = trf("cassette rolling: %s, file %s", car_label(car).c_str(), utf8(path.filename()).c_str());
    std::fprintf(stderr, "cassette: recording %s\n", utf8(path).c_str());
    return true;
}

void TrainView::stop_cassette() {
    const auto state = cassette_recorder_.state();
    if (state == simulation::CassetteRecorderState::idle ||
        state == simulation::CassetteRecorderState::completed ||
        state == simulation::CassetteRecorderState::error) {
        return;
    }
    std::string error;
    const auto session = cassette_recorder_.session();
    if (!cassette_recorder_.stop(session, error)) {
        cassette_last_error_ = tr("stop failed");
        message_ = trf("cassette: %s", error.c_str());
        return;
    }
    message_ = trf("cassette stopped: %s", utf8(cassette_path_.filename()).c_str());
    std::fprintf(stderr, "cassette: stopped %s\n", utf8(cassette_path_).c_str());
}

void TrainView::update_cassette() {
    const auto state = cassette_recorder_.state();
    if (state == simulation::CassetteRecorderState::error) {
        if (!cassette_last_error_.empty()) message_ = trf("cassette: %s", cassette_last_error_.c_str());
        cassette_inserted_ = false;
        cassette_car_key_ = 0;
        return;
    }
    if (!cassette_inserted_) return;

    const auto at = cassette_car();
    if (!at) {
        cassette_inserted_ = false;
        cassette_car_key_ = 0;
        stop_cassette();
        message_ = tr("cassette: the locomotive is gone");
        return;
    }
    const auto u = at->first;
    const auto i = at->second;
    if (state == simulation::CassetteRecorderState::recording ||
        state == simulation::CassetteRecorderState::flushing ||
        state == simulation::CassetteRecorderState::initializing) {
        if (!units_[u].train) return;
        simulation::CassetteSnapshot snapshot;
        fill_cassette_snapshot(snapshot, u, i);
        cassette_recorder_.advance(simulation::train_step, snapshot);
        cassette_clock_s_ += simulation::train_step;
        const auto& state = units_[u].train->cars()[i];
        cassette_distance_m_ = std::max(0.0, state.travelled - cassette_start_travelled_);
        cassette_max_speed_kmh_ = std::max(cassette_max_speed_kmh_, units_[u].train->speed() * 3.6);
        if (cassette_clock_s_ >= cassette_signal_due_s_) {
            cassette_signal_due_s_ += 1.0;
            const auto* klub = legacy_ ? legacy_->klub_state(i) : nullptr;
            if (klub != nullptr) {
                formats::CassetteSignalRecord signal;
                signal.t = cassette_clock_s_;
                signal.coordinate_m = snapshot.coordinate_m;
                signal.aspect = static_cast<std::uint8_t>(klub->signal.aspect[0]);
                signal.frequency_hz = static_cast<std::uint16_t>(std::lround(klub->signal_from_50));
                signal.distance_m = klub->signal.distance;
                signal.permitted_kmh = static_cast<float>(klub->permitted);
                cassette_recorder_.observe_signal(signal);
            }
        }
        return;
    }
    if (state == simulation::CassetteRecorderState::idle ||
        state == simulation::CassetteRecorderState::completed) {
        if (!start_cassette(u, i)) {
            cassette_inserted_ = false;
            cassette_car_key_ = 0;
        }
    }
}

void TrainView::fill_cassette_snapshot(simulation::CassetteSnapshot& snapshot, const std::size_t u, const std::size_t i) {
    const auto& state = units_[u].train->cars()[i];
    const auto& train = *units_[u].train;
    const auto& asked = train.demands_of(i);
    const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr;
    const auto* klub = legacy_ ? legacy_->klub_state(i) : nullptr;
    const auto set = [&](const simulation::CassetteAnalog ch, const float value) {
        const auto index = static_cast<std::size_t>(ch);
        snapshot.analog[index] = value;
        snapshot.analog_available[index] = true;
    };
    const float atmosphere = 1.03322745f;
    set(simulation::CassetteAnalog::actual_speed, train.speed() * 3.6f);
    const float allowed = klub != nullptr ? static_cast<float>(klub->permitted) : static_cast<float>(limit_of(units_[u]).current * 3.6);
    set(simulation::CassetteAnalog::allowed_speed, allowed);
    set(simulation::CassetteAnalog::brake_pipe_pressure, state.pipe * atmosphere);
    set(simulation::CassetteAnalog::equalizing_reservoir_pressure, equalising_of(u, i).value_or(state.auxiliary) * atmosphere);
    set(simulation::CassetteAnalog::brake_cylinder_pressure, state.cylinder * atmosphere);
    set(simulation::CassetteAnalog::main_reservoir_pressure, state.main_reservoir * atmosphere);
    set(simulation::CassetteAnalog::loco_brake_pipe_pressure, state.independent * atmosphere);
    set(simulation::CassetteAnalog::loco_brake_cylinder_pressure, state.cylinder * atmosphere);
    set(simulation::CassetteAnalog::traction_motor_current, state.line_current);
    set(simulation::CassetteAnalog::overhead_line_voltage, state.line_voltage);
    set(simulation::CassetteAnalog::traction_force, state.force / 9806.65f);
    set(simulation::CassetteAnalog::brake_force, state.brake_force / 9806.65f);
    set(simulation::CassetteAnalog::controller_position, static_cast<float>(out && out->has_engine ? out->engine.throttle : driver_ ? driver_->throttle : 0));
    set(simulation::CassetteAnalog::acceleration, state.acceleration);
    set(simulation::CassetteAnalog::direction, static_cast<float>(out && out->has_engine ? out->engine.reverse : driver_ ? driver_->reverser : 0));
    set(simulation::CassetteAnalog::vigilance_level, klub != nullptr && (klub->flags & simulation::klub_flag::vigilance) ? 100.0f : 0.0f);
    set(simulation::CassetteAnalog::ept_mode, asked && (asked->systems & 2u) ? 1.0f : 0.0f);

    if (klub != nullptr) snapshot.set_discrete(simulation::CassetteDiscrete::epk, (klub->flags & simulation::klub_flag::epk_vented) != 0);
    if (asked) {
        snapshot.set_discrete(simulation::CassetteDiscrete::emergency_brake, asked->emergency);
    }
    if (out && out->has_engine) {
        snapshot.buttons.set(simulation::CassetteControl::controller, out->engine.throttle);
        snapshot.buttons.set(simulation::CassetteControl::reverser, out->engine.reverse);
    }

    if (limits_) {
        if (const auto km = limits_->ordinate(train)) snapshot.coordinate_m = *km * 1000.0;
        else snapshot.coordinate_m = state.travelled;
    } else {
        snapshot.coordinate_m = state.travelled;
    }
    snapshot.path_available = true;
    snapshot.gradient_permille = state.grade;
    snapshot.curvature_radius_m = state.radius;
    snapshot.speed_limit_kmh = allowed;
    snapshot.path_flags = 0;
}

void TrainView::stop_tape(const char* why) {
    if (!tape_.recording()) return;
    const auto lines = tape_.lines();
    const auto name = utf8(tape_.path().filename());
    tape_.stop();
    close_brake_log();
    tape_car_key_ = 0;
    message_ = why ? trf("tape stopped (%s): %s, %zu lines", why, name.c_str(), lines)
                   : trf("tape stopped: %s, %zu lines", name.c_str(), lines);
    std::fprintf(stderr, "%s\n", trf("tape: stopped, %zu lines in %s", lines, name.c_str()).c_str());
}

void TrainView::take_dll_tape() {
    // RTSSetIntegerG(7) (0x43939C): a DLL starts the tape on its engine
    // (again: a new file), takes it over from another, or stops it.
    if (!legacy_ || units_.empty()) return;
    const auto request = legacy_->take_tape_request();
    if (!request.set) return;
    if (request.car < 0) {
        stop_tape(tr("by the locomotive's DLL"));
        return;
    }
    const auto i = static_cast<std::size_t>(request.car);
    if (units_.front().host_train != 0 || i >= units_.front().cars.size()) return;
    const auto at = tape_car();
    if (at && at->first == 0 && at->second == i && !request.restart) return;
    start_tape(0, i);
}

TrainView::BrakeControls TrainView::brake_controls_at(const std::size_t u, const std::size_t i) const {
    BrakeControls now;
    if (u >= units_.size() || !units_[u].train) return now;
    const auto& train = *units_[u].train;
    if (i >= train.cars().size()) return now;
    const auto* asked = train.demands_of(i);
    const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr;
    int position = -1;
    if (out && out->has_engine && legacy_) {
        const auto controls = legacy_->cab_brakes(units_[u].host_train, i);
        position = controls.position;
    } else if (driver_ && u == 0 && i == driven_car()) {
        position = static_cast<int>(driver_->brake);
    }
    now.position = position;
    now.ep = asked && (asked->systems & 2u) != 0;
    now.independent = asked ? std::round(asked->independent_brake * 10.0f) / 10.0f : -1.0f;
    now.emergency = asked && asked->emergency;
    now.throttle = out && out->has_engine ? static_cast<int>(out->engine.throttle)
                                          : driver_ ? static_cast<int>(driver_->throttle) : 0;
    now.reverser = out && out->has_engine ? out->engine.reverse
                                          : driver_ ? driver_->reverser : 0;
    return now;
}

void TrainView::report_accelerators() {
    for (auto& unit : units_) {
        if (!unit.train || unit.remote) continue;
        auto fired = unit.train->take_accelerators_fired();
        if (fired.empty()) continue;
        const auto id = unit.train->id();
        auto at = std::find_if(accelerators_fired_.begin(), accelerators_fired_.end(), [&](const FiredAccelerators& f) { return f.train == id; });
        if (at == accelerators_fired_.end()) at = accelerators_fired_.insert(accelerators_fired_.end(), FiredAccelerators{.train = id});
        at->cars.insert(at->cars.end(), fired.begin(), fired.end());
        at->quiet = 0.0;
        const auto& cars = unit.train->cars();
        const auto open = [](const simulation::CarState& car, const std::uint8_t hose, const std::uint8_t cock) {
            return (car.pipe_ends & hose) && !(car.pipe_ends & cock);
        };
        if (!cars.empty() && (open(cars.front(), simulation::pipe_hose_front, simulation::pipe_cock_front) ||
                              open(cars.back(), simulation::pipe_hose_rear, simulation::pipe_cock_rear)))
            at->end_open = true;
    }
    for (auto it = accelerators_fired_.begin(); it != accelerators_fired_.end();) {
        it->quiet += simulation::train_step;
        if (it->quiet < 3.0) {
            ++it;
            continue;
        }
        // The check: two at least among the first four and the last four
        // cars (the instruction's "in the head and the tail").
        const simulation::Train* train = nullptr;
        for (const auto& unit : units_)
            if (unit.train && unit.train->id() == it->train) train = unit.train.get();
        if (train && !train->cars().empty() && it->end_open) {
            const std::size_t count = train->cars().size();
            std::sort(it->cars.begin(), it->cars.end());
            it->cars.erase(std::unique(it->cars.begin(), it->cars.end()), it->cars.end());
            std::size_t head = 0, tail = 0;
            for (const auto car : it->cars) {
                if (car < 4) ++head;
                if (car + 4 >= count) ++tail;
            }
            std::cout << trf("brakes: emergency accelerators fired by the pipe's fall at %zu of %zu cars, %zu among the first four, %zu among the last four: %s",
                             it->cars.size(), count, head, tail,
                             head >= 2 && tail >= 2 ? tr("two or more at each end, the check from the tail passed")
                                                    : tr("fewer than two at an end, the check from the tail failed"))
                      << std::endl;
        }
        it = accelerators_fired_.erase(it);
    }
}

void TrainView::update_tape() {
    if (!tape_.recording()) return;
    // The engine taken out of the game stops it (RTS 0x503A90).
    const auto at = tape_car();
    if (!at || !units_[at->first].train) {
        stop_tape(tr("the locomotive is gone"));
        return;
    }
    if (tape_.advance(simulation::train_step)) tape_.write(tape_record(at->first, at->second));
    log_brakes(simulation::train_step);
}

namespace {

const char* const valve_positions[] = {"I", "II", "III", "IV", "VЭ", "V", "VI"};

// The cars with columns in the brake log: all up to 16, else the first and
// the last 8.
std::vector<std::size_t> brake_log_columns(const std::size_t cars) {
    std::vector<std::size_t> out;
    for (std::size_t k = 0; k < cars; ++k)
        if (cars <= 16 || k < 8 || k + 8 >= cars) out.push_back(k);
    return out;
}

} // namespace

void TrainView::open_brake_log() {
    close_brake_log();
    // Next to the tape: ..._trainlog_rts.txt -> ..._trainlog_openrts.csv.
    auto name = tape_.path().filename().wstring();
    const std::wstring tail = L"_rts.txt";
    if (name.size() > tail.size() && name.compare(name.size() - tail.size(), tail.size(), tail) == 0) {
        name.replace(name.size() - tail.size(), tail.size(), L"_openrts.csv");
    } else {
        name += L".openrts.csv";
    }
    brake_log_path_ = tape_.path().parent_path() / name;
    brake_log_ = std::make_unique<std::ofstream>(brake_log_path_, std::ios::binary);
    if (!*brake_log_) {
        std::fprintf(stderr, "%s\n", trf("brake log: cannot write %s", utf8(brake_log_path_).c_str()).c_str());
        brake_log_.reset();
        return;
    }
    *brake_log_ << "\xEF\xBB\xBF"; // UTF-8, for Excel
    brake_log_time_ = 0.0;
    brake_log_due_ = 0.0;
    brake_log_last_ = {};
    brake_log_cars_.clear();
    brake_log_block_.reset();
    std::fprintf(stderr, "%s\n", trf("brake log: %s", utf8(brake_log_path_).c_str()).c_str());
}

void TrainView::close_brake_log() {
    brake_log_.reset();
}

void TrainView::brake_log_header() {
    auto& f = *brake_log_;
    f << "время;с_начала;событие;скорость_кмч;км;сигнал;до_сигнала_м;воздух;поезда_с_DLL;кран;кран_состояние;"
         "редуктор;КК;блокировка_367;АЛСН_вкл;огонь_АЛСН;вспом_цель;ЭПТ;цель_ЭПТ;УР;экстренное;вагонов_в_экстренном;ГР;подача_ГР;тяга_кН;тормоз_кН;контроллер;реверс;"
         "DLL_УР;DLL_темп_ТМ;DLL_ЭПТ;DLL_вспом;DLL_системы;ТЦ_мин;ТЦ_макс;рельсы;тележек_в_юзе;колодки_влажность_ср;колодки_нагрев_макс;тележек_горит";
    for (const auto k : brake_log_cars_) {
        const auto n = std::to_string(k + 1);
        f << ";в" << n << "_ТМ;в" << n << "_ЗР;в" << n << "_РК;в" << n << "_ТЦ;в" << n << "_вспом";
    }
    // At the end, so the columns before stay where they were (the tape's
    // analysis: tape::JournalExtra).
    f << tape::journal_extra_header() << "\r\n";
}

void TrainView::log_brakes(const double dt) {
    if (!brake_log_) return;
    const auto at = tape_car();
    if (!at || !units_[at->first].train) return;
    const auto u = at->first;
    const auto i = at->second;
    const auto& train = *units_[u].train;
    const auto& cars = train.cars();
    if (i >= cars.size()) return;
    brake_log_time_ += dt;
    brake_log_due_ -= dt;
    const auto& car = cars[i];
    const auto* asked = train.demands_of(i);
    const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr;
    // The valve's position: the keyboard's, or the cab's 395 control under
    // MaDaDev's Brakes.dll (BR_395ID1); -1 when not known.
    int position = -1;
    int raw = -1;
    trainplugin::CabBrakes controls;
    if (out && out->has_engine) {
        // As the valve reads the cab's states (the ВЛ80С numbers them VI..I).
        controls = legacy_->cab_brakes(units_[u].host_train, i);
        position = controls.position;
        raw = controls.raw;
    } else if (driver_ && u == 0 && i == driven_car()) {
        position = raw = static_cast<int>(driver_->brake);
    }
    BrakeControls now;
    now.position = position;
    now.ep = asked && (asked->systems & 2u) != 0;
    now.independent = asked ? std::round(asked->independent_brake * 10.0f) / 10.0f : -1.0f;
    now.emergency = asked && (asked->emergency || asked->epk_vent); // the ЭПК's exhaust too
    now.throttle = out && out->has_engine ? static_cast<int>(out->engine.throttle) : driver_ ? static_cast<int>(driver_->throttle) : 0;
    now.reverser = out && out->has_engine ? out->engine.reverse : driver_ ? driver_->reverser : 0;
    std::string event;
    const auto add = [&](const std::string& what) { event += (event.empty() ? "" : ", ") + what; };
    // Where an emergency front started, and why (testers 2026-12-05: the
    // pipe "went off by itself" on the move).
    bool fronts = false;
    std::vector<const char*> front_causes; // the fronts' own causes (not a controller's: that one's is below)
    for (const auto& start : units_[u].train->take_emergency_starts()) {
        using Cause = simulation::Train::EmergencyStart::Cause;
        if (start.cause == Cause::open_end) front_causes.push_back(tape::journal_cause_open_end);
        else if (start.cause == Cause::fast_fall) front_causes.push_back(tape::journal_cause_fast_fall);
        else if (start.cause == Cause::script) front_causes.push_back(tape::journal_cause_script);
        const char* why = start.cause == Cause::valve      ? tr("its controller: the driver's valve in VI, the ЭПК or its DLL's vent")
                          : start.cause == Cause::open_end ? tr("an emergency accelerator at an open end of the pipe")
                          : start.cause == Cause::fast_fall ? tr("an emergency accelerator: the pipe fell fast at its car")
                          : start.cause == Cause::script   ? tr("its distributor's script")
                                                           : tr("in emergency when its state was restored");
        std::cout << trf("brakes: an emergency front started at car %zu: %s", start.car + 1, why) << std::endl;
        add("волна экстренного от вагона " + std::to_string(start.car + 1) + ": " + why);
        fronts = true;
    }
    if (brake_log_last_.position != -2) {
        if (now.position != brake_log_last_.position) add(std::string("кран ") + (position >= 0 ? valve_positions[position] : "?"));
        if (now.ep != brake_log_last_.ep) add(now.ep ? "ЭПТ вкл" : "ЭПТ выкл");
        if (now.independent != brake_log_last_.independent) add("вспом " + trf("%.1f", now.independent));
        if (now.emergency != brake_log_last_.emergency) add(now.emergency ? "экстренное" : "экстренное снято");
        if (now.throttle != brake_log_last_.throttle) add("контроллер " + std::to_string(now.throttle));
        if (now.reverser != brake_log_last_.reverser) add("реверс " + std::to_string(now.reverser));
    } else {
        add("начало");
    }
    const bool changed = !(now == brake_log_last_) || fronts;
    brake_log_last_ = now;
    if (!changed && brake_log_due_ > 0.0) return;
    if (brake_log_due_ <= 0.0) brake_log_due_ += 0.5;
    if (brake_log_due_ <= 0.0) brake_log_due_ = 0.5;
    // The header again when the cars changed (coupled, cut).
    if (const auto columns = brake_log_columns(cars.size()); columns != brake_log_cars_) {
        brake_log_cars_ = columns;
        brake_log_header();
    }
    auto& f = *brake_log_;
    const auto num = [](const double v, const int digits = 3) {
        char text[32];
        std::snprintf(text, sizeof text, "%.*f", digits, v);
        return std::string(text);
    };
    const auto clock = static_cast<long>(std::floor(day_time_)) % 86400;
    char time_text[16];
    std::snprintf(time_text, sizeof time_text, "%02ld:%02ld:%02ld", clock / 3600, clock / 60 % 60, clock % 60);
    f << time_text << ';' << num(brake_log_time_, 2) << ';' << event << ';' << num(train.speed() * 3.6, 2) << ';';
    if (const auto km = limits_->ordinate(train)) f << num(*km, 3);
    f << ';';
    if (signals_) {
        if (const auto next = signals_->ahead(train); next.valid) f << formats::to_string(next.aspect) << ';' << num(next.distance, 0);
        else f << ';';
    } else {
        f << ';';
    }
    f << ';' << "реалистичный" << ';';
    if (legacy_ && out) {
        const auto mode = legacy_->air();
        f << (mode == trainplugin::DllAir::own_valve ? "кран openRTS" : mode == trainplugin::DllAir::dll_valve ? "кран DLL" : "RTS");
    } else {
        f << '-';
    }
    f << ';' << (position >= 0 ? valve_positions[position] : "-") << ';' << raw << ';';
    // The reducer's charging pressure, the combined valve (усл. 114).
    if (controls.charging > 0.0f) f << num(controls.charging, 1);
    f << ';' << (out && out->has_engine ? (controls.combined == 1 ? "двойная тяга" : controls.combined == 2 ? "экстренное" : "нормальное") : "")
      << ';' << (out && out->has_engine ? (controls.blocked ? "выкл" : "вкл") : "") << ';' << (out && out->has_engine ? std::to_string(static_cast<std::int16_t>(out->engine.alsn_on)) : std::string())
      << ';' << (out ? std::to_string(out->cab_aspect) : std::string()) << ';';
    f << (asked ? num(asked->independent_brake) : "") << ';' << (now.ep ? 1 : 0) << ';' << (asked ? num(asked->ep_value) : "") << ';';
    if (const auto ur = equalising_of(u, i)) f << num(*ur);
    f << ';' << (now.emergency ? 1 : 0) << ';' << train.emergency_cars() << ';' << num(car.main_reservoir) << ';'
      << (asked ? num(asked->main_reservoir_rate, 4) : "") << ';';
    double force = 0.0, brake = 0.0;
    float least = 99.0f, most = 0.0f;
    for (const auto& c : cars) {
        force += c.force;
        brake += c.brake_force;
        const float cylinder = (std::max)(c.cylinder, c.independent);
        least = (std::min)(least, cylinder);
        most = (std::max)(most, cylinder);
    }
    f << num(force / 1000.0, 1) << ';' << num(brake / 1000.0, 1) << ';' << now.throttle << ';' << now.reverser << ';';
    if (out && out->has_engine) {
        f << num(out->engine.equalising) << ';' << num(out->engine.train_pipe_rate) << ';' << num(out->engine.ep_value) << ';'
          << num(out->engine.independent_brake) << ';' << out->engine.systems;
    } else {
        f << ";;;;";
    }
    f << ';' << num(least) << ';' << num(most);
    // The rails, the bogies sliding, the shoes' wetness (mean) and warmth (most).
    {
        static constexpr const char* rails_names[] = {"RTS", "сухие", "мокрые", "снег", "лёд", "листва"};
        int sliding = 0, burning = 0;
        float wet = 0.0f, heat = 0.0f;
        for (const auto& c : cars) {
            for (const auto& s : c.shoe_state) {
                sliding += s.sliding ? 1 : 0;
                burning += s.burning ? 1 : 0;
                wet += s.wet;
                heat = (std::max)(heat, s.heat);
            }
        }
        f << ';' << rails_names[static_cast<int>(train.settings().rails)] << ';' << sliding << ';'
          << num(cars.empty() ? 0.0f : wet / static_cast<float>(cars.size() * 2)) << ';' << num(heat, 1) << ';' << burning;
    }
    for (const auto k : brake_log_cars_) {
        const auto& c = cars[k];
        const bool rk = c.definition && (c.definition->brakes.system & 5) &&
                        simulation::distributor_kind(*c.definition) == simulation::DistributorKind::vr483;
        f << ';' << num(c.pipe) << ';' << num(c.auxiliary) << ';' << (rk ? num(c.control) : std::string()) << ';' << num(c.cylinder) << ';'
          << num(c.independent);
    }
    // For the tape's analysis (docs/tape.md): what the game knows, empty
    // where it does not (a DLL's own devices).
    {
        tape::JournalExtra extra;
        const simulation::KlubState* klub = nullptr;
        if (u == 0 && legacy_) {
            klub = legacy_->klub_state(i);
            if (!klub) klub = legacy_->klub_state(driven_car());
        }
        // The number entered: the КЛУБ's, else САВПЭ's (the driven train's).
        if (klub && klub->train_number) extra.train_number = klub->train_number;
        else if (u == 0 && savpe_panel_ && savpe_panel_->train()) extra.train_number = savpe_panel_->train();
        // The kind of traffic: a multiple unit by the makeup, else by the
        // number, else by the cars when all of one kind (tape::train_kind).
        tape::TrainMakeup makeup;
        for (const auto& c : cars) {
            if (!c.definition) continue;
            ++makeup.cars;
            makeup.length += c.definition->length;
            if (c.definition->engine) {
                const bool seated = c.definition->passenger_capacity > 0.0f;
                makeup.seated_engines += seated ? 1 : 0;
                if (c.definition->engine->max_power >= tape::traction_power_w) {
                    ++makeup.traction;
                    makeup.seated_traction += seated ? 1 : 0;
                }
            } else if (c.definition->kind == formats::WagonKind::passenger) {
                ++makeup.passenger_cars;
            } else if (c.definition->kind == formats::WagonKind::freight) {
                ++makeup.freight_cars;
            }
        }
        extra.kind = tape::train_kind(makeup, extra.train_number);
        // The emergency's cause: the engine's request as the model tells it
        // (the ЭПК's exhaust: the КЛУБ's КОН or the ЭПК; the valve in VI);
        // a DLL's vent of its own unknown, left empty. The fronts' started
        // here by their cars.
        std::string cause;
        const auto add_cause = [&](const char* what) {
            if (cause.find(what) == std::string::npos) cause += (cause.empty() ? "" : ", ") + std::string(what);
        };
        if (asked && asked->epk_vent)
            add_cause(klub && (klub->device & simulation::klub_device::kon_vented) ? tape::journal_cause_kon : tape::journal_cause_epk);
        if (asked && asked->emergency && position == 6) add_cause(tape::journal_cause_valve);
        for (const auto* what : front_causes) add_cause(what);
        extra.emergency_cause = cause;
        if (klub) {
            if (!brake_log_block_) {
                const auto* definition = cars[i].definition;
                const auto* engine = definition && definition->engine ? &*definition->engine : nullptr;
                brake_log_block_ = engine && (trainplugin::klub_parameters(*engine).settings.setup & 8u) != 0;
            }
            extra.klub = *brake_log_block_ ? "БЛОК" : "КЛУБ-У";
            extra.klub_mode = (klub->flags & simulation::klub_flag::double_traction) ? "двойная тяга"
                              : (klub->flags & simulation::klub_flag::train_mode) ? "поездной"
                                                                                  : "маневровый";
            extra.map = (klub->track & 0x7Fu) != 0 && !klub->ek_off ? 1 : 0;
            extra.k799 = (klub->flags & simulation::klub_flag::white_799) ? 1 : 0;
            // The ВК taken: on КЖ (20 km/h past the signal at stop), or with
            // the РБ on К (Б).
            extra.vk = (klub->flags & simulation::klub_flag::permit_20) ? 1 : (klub->flags & simulation::klub_flag::white_permit) ? 2 : 0;
        }
        // The speed set for the track: the posts' for the train's category,
        // else the route's (a scenario's own limits not taken: they are the
        // tape's limit in force).
        if (limits_) {
            const auto set = limits_->evaluate(train, units_[u].speed_category(), 3000.0, u == 0 && driven_from_rear());
            const float limit = set.current > 0.0f ? set.current : limits_->route_limit();
            if (limit > 0.0f && limit < 99.9f) extra.track_limit_kmh = limit * 3.6f;
        }
        int slipping = 0;
        for (const auto& c : cars) slipping += std::popcount(c.wheelslip);
        extra.slipping_axles = slipping;
        f << tape::journal_extra_cells(extra);
    }
    f << "\r\n";
    f.flush();
}

std::optional<float> TrainView::equalising_of(const std::size_t u, const std::size_t i) const {
    // The valve working the pipe under the realistic air (the DLL's УР
    // taken, or openRTS's valve over it).
    if (u < units_.size()) {
        if (const auto* asked = units_[u].train->demands_of(i); asked) {
            if (asked->equalising_kept >= 0.0f) return asked->equalising_kept;
            if (asked->equalising >= 0.0f) return asked->equalising;
        }
    }
    if (const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr; out && out->has_engine) {
        // What its DLL keeps in Engine::UR (not every DLL fills it).
        if (out->engine.equalising > 0.0f) return out->engine.equalising;
        return std::nullopt;
    }
    if (u == 0 && driver_ && i == driven_car()) return driver_->equalising;
    return std::nullopt;
}

simulation::TapeRecord TrainView::tape_record(const std::size_t u, const std::size_t i) {
    simulation::TapeRecord r;
    const auto& unit = units_[u];
    const auto& train = *unit.train;
    const auto& states = train.cars();
    if (i >= states.size() || i >= unit.cars.size()) return r;
    const auto& car = unit.cars[i];
    const auto& state = states[i];
    r.velocity = state.velocity;
    r.game_time = static_cast<std::int32_t>(std::floor(day_time_));
    // The obeyed signal ahead (train +0xA0 / +0x7C, the signal pass 0x508520).
    if (signals_) {
        if (const auto next = signals_->ahead(train); next.valid) {
            r.signal = static_cast<std::uint32_t>(next.aspect);
            tape_signal_distance_ = static_cast<float>(next.distance);
        }
    }
    r.signal_distance = tape_signal_distance_;
    r.train_pipe = state.pipe;
    r.independent = state.independent;
    r.cylinder = state.cylinder;
    // Wagon::TrPos[0]: where the car's front is on the track.
    if (const auto placements = train.placements(); i < placements.size()) {
        const auto& p = placements[i].front;
        r.tile_x = p.tile_x;
        r.tile_z = p.tile_z;
        r.x = static_cast<float>(p.x);
        r.y = static_cast<float>(p.y);
        r.z = static_cast<float>(p.z);
    }
    r.pantographs = pantographs_up(u, i);
    const auto* engine = car.definition && car.definition->engine ? &*car.definition->engine : nullptr;
    if (engine) r.kind = engine->kind == formats::EngineKind::electric ? 3 : engine->kind == formats::EngineKind::diesel ? 2 : 0;
    if (const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr; out && out->has_engine) {
        // What its DLL keeps in Engine (0x5050B0 reads locoA).
        r.throttle = out->engine.throttle;
        r.sanding = static_cast<float>(out->engine.sanding);
        r.ep = (out->engine.systems & 2u) != 0;
        r.equalising = equalising_of(u, i).value_or(out->engine.equalising);
        r.consumption = r.kind == 3 ? out->engine.power_consuming * 0.001f : r.kind == 2 ? out->engine.fuel_consuming : 0.0f;
    } else if (u == 0 && driver_ && i == driven_car()) {
        // The keyboard driver's handles; the power the engine drew, kW.
        r.throttle = driver_->throttle;
        r.sanding = state.sanding ? 1.0f : 0.0f;
        r.ep = driver_->ep_brake;
        r.equalising = driver_->equalising;
        r.consumption = r.kind == 3 ? state.power * 0.001f : 0.0f;
    } else {
        r.sanding = state.sanding ? 1.0f : 0.0f;
    }
    // The speed in force (0x4FB630): the posts', else the route's SpeedLimit
    // (100 m/s when the .trk has none).
    r.speed_limit = limits_ && limits_->route_limit() > 0.0f ? limits_->route_limit() : 100.0f;
    if (limits_) {
        if (const auto now = limit_of(unit); now.current > 0.0f) r.speed_limit = now.current;
        if (const auto km = limits_->ordinate(train)) r.ordinate = static_cast<float>(*km);
    }
    const std::tm clock = local_now();
    r.clock_hour = static_cast<std::uint16_t>(clock.tm_hour);
    r.clock_minute = static_cast<std::uint16_t>(clock.tm_min);
    r.clock_second = static_cast<std::uint16_t>(clock.tm_sec);
    r.mass = train.mass();
    r.cars = static_cast<std::uint32_t>(unit.cars.size());
    for (const auto& c : unit.cars)
        if (c.definition && c.definition->engine && !c.cold) ++r.locomotives;
    r.length = train.length();
    r.season = season_;
    r.weather = weather_;
    // openRTS's КЛУБ: its permitted speed and why (the tape's 47, 48), the
    // car's own or the driven car's.
    if (u == 0 && legacy_) {
        const auto* klub = legacy_->klub_state(i);
        if (!klub) klub = legacy_->klub_state(driven_car());
        if (klub) {
            r.klub_permitted = simulation::klub_why_permitted(*klub);
            r.klub_why = simulation::klub_why_text(*klub);
        }
    }
    return r;
}

void TrainView::feed_world(const Unit& unit) {
    auto* driver = legacy_ ? legacy_->driver() : nullptr;
    if (!driver) return;
    auto& world = driver->world();
#ifdef OPENRTS_HAS_RMLUI
    // The player's clicks on his train's displays' buttons: its DLLs take
    // them at the next step (OpenRTS_NextDisplayEvent), each by its car.
    if (displays_ && &unit == &units_.front()) {
        for (auto& e : displays_->take_events()) {
            std::cout << trf("displays: '%s' of car %u: button '%s' (%s)", e.display.c_str(), e.car, e.event.c_str(), e.value.c_str())
                      << std::endl;
            if (unit.host_train != 0 || world.display_events.size() >= 64) continue;
            for (std::size_t i = 0; i < unit.cars.size(); ++i) {
                if (unit.cars[i].key != e.car) continue;
                world.display_events.push_back({.car = static_cast<std::uint32_t>(i),
                                                .display = std::move(e.display),
                                                .event = std::move(e.event),
                                                .value = std::move(e.value),
                                                .number = e.number});
                break;
            }
        }
    }
#endif
    // The car the tape rolls on, for RTSGetInteger 7 (one outside the
    // player's train: "another locomotive" to every DLL).
    world.tape_car = -1;
    if (tape_.recording()) {
        const auto at = tape_car();
        world.tape_car = at && at->first == 0 && unit.host_train == 0 ? static_cast<std::int32_t>(at->second)
                                                                         : std::numeric_limits<std::int32_t>::max();
    }
    world.day_time = day_time_;
    world.night = night_;
    world.keyboard = keyboard_;
    world.pad_keys = keyboard_ ? pad_keys_ : std::vector<std::uint8_t>{};
    world.rear_desk = at_rear_desk();
    world.cab_windows.clear();
    if (cab_ && engineer_car_ == cab_car_)
        for (std::size_t j = 0; j < cab_->description().windows.size(); ++j) world.cab_windows.push_back(cab_->window_wanted(j) ? 1 : 0);
    world.limits_without_tolerance = limits_without_tolerance_;
    world.klub_objects = klub_objects_;
    // The ALSN's frequency under the cab (openRTS's КЛУБ takes no codes on
    // another): the route's line there, whatever the pantographs.
    if (electrification_ && unit.train->placed()) {
        if (electrification_->mode() == simulation::Electrification::Mode::none) {
            alsn_frequency_ = 50.0f;
        } else if (const auto centres = unit.train->car_centres(); !centres.empty() && centres.size() <= unit.cars.size()) {
            const std::size_t at = &unit == &units_.front() && cab_car_ < centres.size() ? cab_car_ : 0;
            const auto& car = unit.cars[at];
            const auto* engine = car.definition && car.definition->engine ? &*car.definition->engine : nullptr;
            const auto& t = centres[at];
            const auto line = electrification_->at(t.node(), t.offset(), t.pose(), engine);
            if (line.state == simulation::LineState::live && line.supply.voltage > 0.0f) alsn_frequency_ = line.supply.frequency > 0.0f ? 25.0f : 50.0f;
        }
    }
    world.alsn_frequency = alsn_frequency_;
    // The SMS objects' trigger pairs (RTSIsSMSTriggerOn): the exterior and
    // cab scripts and the libraries' own (the sounds are this side's).
    world.sound_pairs.clear();
    for (std::size_t i = 0; i < unit.cars.size(); ++i) {
        const auto& car = unit.cars[i];
        const auto add = [&](const audio::SoundInstance* sound, const std::int16_t object) {
            if (!sound) return;
            const auto pairs = sound->trigger_pairs();
            if (!pairs) return;
            dllhost::SoundPairState s{.car = static_cast<std::uint32_t>(i), .object = object};
            std::copy(pairs->on.begin(), pairs->on.end(), s.on);
            std::copy(pairs->known.begin(), pairs->known.end(), s.known);
            world.sound_pairs.push_back(s);
        };
        add(car.sound.get(), dllhost::sound_exterior);
        add(car.cab_sound.get(), dllhost::sound_cabin);
        for (const auto& aux : car.aux_sounds) add(aux.instance.get(), static_cast<std::int16_t>(aux.library));
    }
    // The route's part (the track items, the coordinate, the limits, the
    // signals, ALSN, the ЭК's map) from the simulation's objects
    // (trainplugin::DllWorldFeed, docs/car-architecture.md step 5 part 2).
    trainplugin::DllRoute route{.signals = signals_, .limits = limits_.get()};
    if (signals_) {
        if (const auto* units = signal_units()) {
            route.route_database = &units->database;
            route.item_unit = &units->item_unit;
        }
        // openRTS's КЛУБ's map: the entered track's target from the front.
        if (klub_map_ && own_klub_ == 1) route.electronic_map = electronic_map();
    }
    driver->feed_route(route, {.train = unit.train.get(),
                               .limit = limit_of(unit),
                               .category = unit.speed_category(),
                               .from_rear = driven_from_rear(),
                               .items_wanted = legacy_->items_wanted()});
}

std::optional<glm::mat4> TrainView::riding_body() const {
    if (units_.empty() || !engineer_.inside() || engineer_car_ >= units_.front().cars.size()) return std::nullopt;
    // As drawn: the cab he is in at rest on its springs (the camera sways instead).
    if (const auto body = body_pose(units_.front(), engineer_car_, false)) return body->transform;
    return std::nullopt;
}

bool TrainView::driven_from_rear() const {
    if (units_.empty() || units_.front().role != Role::driven || cab_car_ >= units_.front().cars.size()) return false;
    const auto& unit = units_.front();
    const auto& car = unit.cars[cab_car_];
    const bool cab_turned = car.definition && car.definition->engine && !car.definition->engine->cabin.empty()
                            && car.definition->engine->cabin_param == 1;
    // The train's own car (its flip as the train runs it, as the DLLs get it).
    const bool flipped = unit.train && cab_car_ < unit.train->cars().size() ? unit.train->cars()[cab_car_].flipped : car.flipped;
    return (flipped != cab_turned) != at_rear_desk();
}

std::optional<bool> TrainView::active_cab_rear() const {
    if (units_.empty() || units_.front().role != Role::driven || cab_car_ >= units_.front().cars.size() || !cab_) return std::nullopt;
    // In another car (a cab he walked into without a desk): his own cab's
    // desk is not known there (at_rear_desk), the last one told stays.
    if (engineer_car_ != cab_car_) return std::nullopt;
    // Seated at a chair of the cab (risen at it too), not a salon's seat;
    // or still where the game put him by its chair.
    const bool seated = engineer_.mode() == Engineer::Mode::seated && !engineer_.in_passenger_seat();
    const bool put = put_at_desk_ && engineer_.mode() == Engineer::Mode::standing;
    if (!seated && !put) return std::nullopt;
    return driven_from_rear();
}

bool TrainView::at_rear_desk() const {
    // A cab with chairs at both of its ends (one shape, two desks: the
    // ЧС4т), the player at one behind its middle (the chair he sits in or
    // last took; 2026-11-30: after his cab change the train still ran from
    // the desk left, its ALSN from the cars' side).
    if (!cab_ || engineer_car_ != cab_car_) return false;
    const auto& chairs = cab_->description().chairs;
    bool front = false, rear = false;
    for (const auto& c : chairs) {
        front = front || c.position[2] > 1.0f;
        rear = rear || c.position[2] < -1.0f;
    }
    if (!front || !rear) return false;
    const auto chair = engineer_.chair();
    return chair < chairs.size() && chairs[chair].position[2] < 0.0f;
}

std::uint32_t TrainView::signal_aspect(const Unit& unit) const {
    if (!signals_) return 0;
    const auto next = signals_->ahead(*unit.train);
    return next.valid ? static_cast<std::uint32_t>(next.aspect) : 0u;
}

// RTS takes a pantograph as up from its animation parts (0x5031D8), so the
// line comes when it has risen; without animated pantographs, from what the
// DLL wants or, without a DLL, while the train works. Then the line current,
// the wire's heat and the substations' load (0x503CE4).
std::uint8_t TrainView::pantographs_up(const std::size_t u, const std::size_t i) const {
    if (u >= units_.size() || i >= units_[u].cars.size()) return 0;
    const auto& unit = units_[u];
    const auto& car = unit.cars[i];
    const auto* engine = car.definition && car.definition->engine ? &*car.definition->engine : nullptr;
    if (!engine || engine->kind != formats::EngineKind::electric) return 0;
    std::uint8_t raised = 0;
    if (!car.pantograph_nodes.empty() && car.pantograph_frames >= 2) {
        const float last = static_cast<float>(car.pantograph_frames - 1u);
        const auto& rise = pantographs_of(car).rise;
        for (const auto& [node, number] : car.pantograph_nodes) {
            if (rise[number - 1u] * last >= last - 0.01f) raised |= static_cast<std::uint8_t>(1u << (number - 1u));
        }
    } else if (const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr) {
        raised = out->panto_raised;
    } else if (u == 0 && native_ && i == native_car_) {
        raised = static_cast<std::uint8_t>(native_->outputs().pantographs);
    } else {
        const bool working = unit.role != Role::standing && !unit.train->asleep();
        raised = working && !car.cold && !(u == 0 && pantographs_down_) ? 1 : 0;
    }
    return raised;
}

void TrainView::feed_line() {
    electrification_->advance_loads(simulation::train_step);
    for (std::size_t u = 0; u < units_.size(); ++u) {
        auto& unit = units_[u];
        if (!unit.train->placed()) continue;
        const auto& states = unit.train->cars();
        std::vector<std::uint8_t> raised(states.size(), 0);
        bool electric = false;
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            const auto& car = unit.cars[i];
            const auto* engine = car.definition && car.definition->engine ? &*car.definition->engine : nullptr;
            if (!engine || engine->kind != formats::EngineKind::electric) continue;
            electric = true;
            raised[i] = pantographs_up(u, i);
        }
        const auto line = electrification_->apply(*unit.train, raised, simulation::train_step);
        if (u == 0) {
            line_ = line;
            line_engines_ = electric;
        }
    }
    // A pantograph that burnt the wire (LocoFlags 0x200: no line for it for 60 s).
    for (const auto& burn : electrification_->take_burns()) {
        const auto* unit = find_unit(burn.train);
        message_ = unit == &units_.front() ? trf("car %zu burnt the contact wire (%.0f A at a pantograph)", burn.car + 1, burn.current)
                                           : trf("a train burnt the contact wire (%.0f A at a pantograph)", burn.current);
    }
}

void TrainView::apply_default_systems(const SceneInput& input) {
    if (units_.empty() || units_.front().role != Role::driven || legacy_ || native_) return;
    auto& unit = units_.front();
    // The driven engine's sound and cab sound, or every engine (the sander).
    const auto post = [&](const std::uint32_t trigger, const bool every_engine) {
        for (std::size_t i = 0; i < unit.cars.size(); ++i) {
            auto& car = unit.cars[i];
            const bool driven_engine = i == cab_car_;
            if (!(driven_engine || (every_engine && car.definition && car.definition->engine))) continue;
            sounds_of(car).triggers.push_back(trigger);
            if (driven_engine) sounds_of(car).cab_triggers.push_back(trigger);
        }
    };
    // MSTS's discrete triggers the installed scripts use: 8 / 9 the horn,
    // 10 / 11 the bell (whistle), 4 / 5 the sander, 48 / 49 the doors.
    if (input.horn != horn_) {
        horn_ = input.horn;
        post(horn_ ? 8u : 9u, false);
    }
    if (input.bell) {
        bell_ = !bell_;
        post(bell_ ? 10u : 11u, false);
    }
    // They blow from the main reservoir (the realistic air).
    if (driver_) {
        driver_->horn = horn_;
        driver_->whistle = bell_;
    }
    if (driver_ && driver_->sanding != input.sander) {
        driver_->sanding = input.sander;
        post(input.sander ? 4u : 5u, true);
    }
    if (input.pantographs) {
        pantographs_down_ = !pantographs_down_;
        message_ = pantographs_down_ ? tr("pantographs lowered") : tr("pantographs raised");
    }
    for (const int side : {0, 1}) {
        if (!(side == 0 ? input.doors_right : input.doors_left)) continue;
        auto& open = doors_open_[static_cast<std::size_t>(side)];
        if (!open && std::abs(driven().speed()) > 0.1) {
            message_ = tr("stop the train to open the doors");
            continue;
        }
        open = !open;
        for (auto& car : unit.cars) {
            // The cab's side: a car turned the other way has it under the other GlobalID.
            const std::uint32_t group = (side == 0) != door_side_turned(car) ? 1u : 2u;
            if (!doors_of(car).has_group(group)) continue;
            sounds_of(car).triggers.push_back(open ? 48u : 49u);
        }
        message_ = side == 0 ? (open ? tr("right doors open") : tr("right doors shut")) : (open ? tr("left doors open") : tr("left doors shut"));
    }
}

// The exterior lights of every train: a DLL switches its engine's (LightObj
// Flags: 8 turn on, 1 on, 16 reversed); the other cars' follow their
// Conditions as RTS decides them (simulation/train_lights: 0x4F07D4,
// 0x4FFDF8), fading and cycling their States (0x4FF9B8). Type 0 glows as
// its LightTexture, flat, facing where the light points (seen from the
// front only); types 1..4 light the scene through the shape shaders (RTS
// lights.glsl), the nearest 64 (RTS: nine).
void TrainView::update_neighbour_rooms(const float elapsed, const glm::vec3& eye) {
    neighbour_rooms_now_.clear();
    neighbour_room_keys_.clear();
    portals_.clear();
    if (!neighbour_rooms_ || !viewing_inside() || units_.empty()) return;
    auto& unit = units_.front();
    const std::size_t i = engineer_car_;
    auto* cab = engineer_cab();
    if (!cab || i >= unit.cars.size() || unit.current.empty()) return;
    const auto body = body_pose(unit, i, false);
    if (!body) return;
    const glm::mat4 to_scene = body->transform * cab->placement();
    const auto& doors = cab->description().doors;
    for (std::size_t k = 0; k < doors.size(); ++k) {
        const auto& d = doors[k];
        const bool planed = d.plane.a != std::array<float, 3>{} || d.plane.b != std::array<float, 3>{};
        if (!passage_door(d) || (!d.has_position && !planed) || d.parent >= 0) continue;
        // Which end, as pass_to_next_car: the car's +Z end looks to the
        // front of the train unless the car is turned.
        const float door_z = planed ? (d.plane.a[2] + d.plane.b[2]) * 0.5f : d.position[2];
        const bool toward_front = ((cab->turned() ? -1.0f : 1.0f) * door_z > 0.0f) != unit.cars[i].flipped;
        if ((toward_front && i == 0) || (!toward_front && i + 1 >= unit.cars.size())) continue;
        const std::size_t j = toward_front ? i - 1 : i + 1;
        CabView* room = car_cab(0, j, true);
        if (!room) continue;
        neighbour_room_keys_.push_back(unit.cars[j].key);
        room->poll();
        // Its door at this end opens and shuts with his (RTS 0x4313FC opens
        // the facing door as he goes through).
        const bool want_plus = toward_front ? unit.cars[j].flipped : !unit.cars[j].flipped;
        std::optional<std::size_t> facing;
        float farthest = -1.0f;
        const auto& theirs = room->description().doors;
        for (std::size_t a = 0; a < theirs.size(); ++a) {
            if (!theirs[a].has_position || !passage_door(theirs[a])) continue;
            const float za = (room->turned() ? -1.0f : 1.0f) * theirs[a].position[2];
            if ((za > 0.0f) != want_plus || std::abs(za) <= farthest) continue;
            farthest = std::abs(za);
            facing = a;
        }
        if (facing) room->set_door(*facing, cab->door_wanted(k));
        // Its doors move here unless the car's outer doors move them (update_exterior_doors).
        if (doors_of(unit.cars[j]).doors.empty()) room->step_doors(elapsed);
        // Open, or shut too by the setting (his door's glass shows the next
        // car's room, its own door shut with his).
        if ((!neighbour_rooms_shut_ && cab->door_openness(k) < 0.02f) || portals_.size() >= renderer::max_portals) continue;
        // The doorway: across the door's plane, at its end towards the next
        // car, a little wider and taller than a doorway (his cab's own walls
        // hide what is beyond it).
        float x0 = d.position[0] - 0.45f, x1 = d.position[0] + 0.45f, floor = d.position[1] - 1.1f, z = d.position[2];
        if (planed) {
            x0 = (std::min)(d.plane.a[0], d.plane.b[0]);
            x1 = (std::max)(d.plane.a[0], d.plane.b[0]);
            floor = (std::min)(d.plane.a[1], d.plane.b[1]);
            z = door_z > 0.0f ? (std::max)(d.plane.a[2], d.plane.b[2]) : (std::min)(d.plane.a[2], d.plane.b[2]);
        }
        constexpr float margin = 0.15f, height = 2.4f;
        // In his car's end wall (the door's point): beyond it the gangway
        // (the plane goes on into it), then the next car's end wall at its
        // door's point. His car's outside shows in the gap past its wall's
        // thickness, the next car's outside up to its wall.
        if (d.has_position) z = d.position[2];
        renderer::ModelPortal portal;
        portal.centre = glm::vec3{to_scene * glm::vec4{(x0 + x1) * 0.5f, floor - 0.1f + height * 0.5f, z, 1.0f}};
        portal.across = glm::normalize(glm::vec3{to_scene[0]});
        portal.up = glm::normalize(glm::vec3{to_scene[1]});
        // At least the gangway's width: standing in it he sees its sides
        // through the doorway too (his cab's walls hide the rest from inside).
        portal.half_across = (std::max)((x1 - x0) * 0.5f + margin, 0.7f);
        portal.half_up = height * 0.5f;
        const auto room_body = body_pose(unit, j, false);
        const glm::vec3 next_middle = room_body ? glm::vec3{room_body->transform[3]} : portal.centre;
        if (glm::dot(glm::cross(portal.across, portal.up), next_middle - portal.centre) < 0.0f) portal.across = -portal.across;
        const glm::vec3 normal = glm::normalize(glm::cross(portal.across, portal.up));
        // The next car's end wall (its facing door's point): its outside is
        // cut beyond it, and in the doors' opening from 0.45 m short of it
        // (the ED9M's end door is part of its end wall's node and lies a
        // little nearer than the salon's door point); his own car's outside
        // fills the gangway between, but for its own door within 0.45 m.
        portal.near_cut = 0.15f;
        portal.far_cut = 0.0f;
        portal.near_door = 0.45f;
        portal.door_half_across = (x1 - x0) * 0.5f + 0.1f;
        portal.door_half_up = 0.95f;
        if (facing && room_body && theirs[*facing].has_position) {
            const auto& p = theirs[*facing].position;
            const glm::vec3 wall{room_body->transform * room->placement() * glm::vec4{p[0], p[1], p[2], 1.0f}};
            const float depth = glm::dot(wall - portal.centre, normal);
            portal.far_cut = (std::max)(0.0f, depth + 0.05f);
            portal.far_door = (std::max)(0.0f, depth - 0.45f);
            const auto& q = theirs[*facing].plane;
            if (q.a != std::array<float, 3>{} || q.b != std::array<float, 3>{})
                portal.door_half_across = (std::max)(portal.door_half_across, std::abs(q.a[0] - q.b[0]) * 0.5f + 0.1f);
        }
        // His door's plane goes on into the gangway: standing there his eye
        // is past his wall, and the doorway (the cuts with it) is put just
        // ahead of it, else nothing would be seen through it.
        if (const float past = glm::dot(eye - portal.centre, normal) + 0.15f; past > 0.0f) {
            portal.centre += normal * past;
            portal.near_cut = (std::max)(0.0f, portal.near_cut - past);
            portal.far_cut = (std::max)(0.0f, portal.far_cut - past);
            portal.near_door = (std::max)(0.0f, portal.near_door - past);
            portal.far_door = (std::max)(0.0f, portal.far_door - past);
        }
        // Only while he looks that way (a corner of the doorway in view):
        // else the room is not drawn nor the car's outside cut.
        bool in_view = false;
        for (const float a : {-1.0f, 1.0f}) {
            for (const float b : {-1.0f, 1.0f}) {
                const glm::vec3 corner = portal.centre + portal.across * (a * portal.half_across) + portal.up * (b * portal.half_up);
                const glm::vec3 to = corner - eye;
                const float distance = glm::length(to);
                in_view = in_view || distance < 0.3f || glm::dot(to / distance, look_) > 0.35f;
            }
        }
        if (!in_view) continue;
        neighbour_rooms_now_.push_back({j, portals_.size()});
        portals_.push_back(portal);
    }
}

// A car's light in the car's shape (its State `s`; `turned`: a DLL's flag
// 16, the light turned round).
glm::mat4 TrainView::car_light_local(const formats::LightDefinition& light, const formats::LightState& s, const bool turned) {
    float yaw = glm::radians(s.azimuth[1]);
    if (turned) yaw += pi;
    // RTS (loader 0x50036C): X angle -Elevation, Y angle Azimuth + pi, the
    // lamp facing its -Z (OpenGL's). In ours, facing +Z, that is a turn by
    // +Elevation: a positive Elevation dips (the 2ES4k's headlights, +3), a
    // negative one lifts (the ChS7's roof lamp on its sloping front, -38).
    const float pitch = glm::radians(s.elevation[0]);
    glm::mat4 local = glm::translate(glm::mat4{1.0f}, glm::vec3{s.position[0], s.position[1], s.position[2]});
    local = glm::rotate(local, yaw, glm::vec3{0.0f, 1.0f, 0.0f});
    local = glm::rotate(local, pitch, glm::vec3{1.0f, 0.0f, 0.0f});
    // RTS (the car's light objects, 0x4F11A7): a light source (Type 1) for
    // the train's last car (Unit 3 or 5) is written as if at the front and
    // turned round the car's middle (Position x and z negated, its angle +
    // 180). The VL80T's rear section has its marker beams at +7.6 (the
    // coupling end) and their glows, not turned, at -7.6 (its cab).
    if (light.type != 0 && (light.unit == 3 || light.unit == 5)) local = glm::rotate(glm::mat4{1.0f}, pi, glm::vec3{0.0f, 1.0f, 0.0f}) * local;
    return local;
}

std::vector<formats::LightDefinition>* TrainView::car_lights(const std::uint64_t train, const std::size_t car) {
    auto* unit = find_unit(train);
    if (!unit || car >= unit->cars.size() || !unit->cars[car].definition) return nullptr;
    for (auto& owned : stock_)
        if (owned.get() == unit->cars[car].definition) return &owned->lights;
    return nullptr;
}

std::string TrainView::save_car_lights(const std::uint64_t train, const std::size_t car, const std::string& mod) {
    auto* unit = find_unit(train);
    auto* lights = car_lights(train, car);
    if (!unit || !lights) return tr("no such car");
    if (install_root_.empty()) return tr("no installation to keep the mod in");
    const auto kept = *lights;
    if (!mod.empty()) remember("inspector_mod", mod);
    bool listed = false;
    std::string error;
    (void)keep_in_companion(
        unit->cars[car], [&](const std::string_view old) { return formats::set_override_lights(old, kept); },
        [&](formats::WagonDefinition& owned) { owned.lights = kept; }, listed, error);
    if (!error.empty()) return error;
    std::string text = trf("%s: %zu lights kept in MODS_OPENRTS/%s", unit->cars[car].file.c_str(), kept.size(), edits_mod().c_str());
    if (listed) text += std::string(" ") + tr("(the mod was added to openrts.ini)");
    return text;
}

void TrainView::revert_car_lights(const std::uint64_t train, const std::size_t car) {
    auto* unit = find_unit(train);
    auto* lights = car_lights(train, car);
    if (!unit || !lights || !vfs_) return;
    const auto& c = unit->cars[car];
    auto fresh = formats::load_wagon(*vfs_, c.folder, c.file, c.engine, stock_rules());
    if (fresh.ok()) *lights = std::move(fresh.lights);
}

void TrainView::hold_car_light(const std::uint64_t train, const std::size_t car, const std::optional<std::pair<std::size_t, std::size_t>> light) {
    const auto* unit = find_unit(train);
    held_light_type_ = light && unit && car < unit->cars.size() ? unit->cars[car].definition : nullptr;
    if (light) {
        held_light_ = light->first;
        held_light_state_ = light->second;
    }
}

std::optional<glm::mat4> TrainView::car_light_place(const std::uint64_t train, const std::size_t car, const std::size_t light,
                                                    const std::size_t state) const {
    const auto* unit = find_unit(train);
    if (!unit || car >= unit->cars.size() || !unit->cars[car].definition) return std::nullopt;
    const auto& lights = unit->cars[car].definition->lights;
    if (light >= lights.size() || lights[light].states.empty()) return std::nullopt;
    const auto body = body_pose(*unit, car, !(unit == &units_.front() && viewing_inside() && car == engineer_car_));
    if (!body) return std::nullopt;
    const auto& l = lights[light];
    return body->transform * car_light_local(l, l.states[(std::min)(state, l.states.size() - 1)], false);
}

void TrainView::update_lights(const float elapsed, const glm::vec3& eye) {
    // Every train's lights a frame: the ЭД9М's head cars have 920 each (its
    // route board's 900 dots, MARSHUZ), a matrix a lit one.
    OPENRTS_ZONE("trains: lights");
    light_glows_.clear();
    light_beams_.clear();
    interior_lights_.clear();
    if (units_.empty()) return;
    auto& unit = units_.front();
    // The lamps of the cab or salon the engineer is in (InternalLight State:
    // the DLL's SwitchLight or GM_LIGHT_ON by GlobalID), RTS's LightsInt;
    // then (openRTS) those of the next cars' rooms he sees into. As many
    // as RTS's config.ini Shader.NumLightsInt (64 without it; rts1.exe
    // 0x405D2C, the shaders' %NumLightsInt%), the first burning ones in
    // LightSources' order.
    const auto lamp_limit = static_cast<std::size_t>(
        std::clamp(rts_config_value(rts_config_, "shader.numlightsint").value_or(64.0f), 1.0f,
                   static_cast<float>(renderer::max_interior_lights)));
    const auto add_lamps = [&](const CabView* cab, const std::size_t car_index, std::vector<float>& lamp_level, const bool sway) {
        const auto& lamps = cab->description().lights;
        const auto* out = interior_output(car_index);
        const auto body = body_pose(unit, car_index, sway);
        lamp_level.resize(lamps.size(), 0.0f);
        for (std::size_t k = 0; k < lamps.size() && body; ++k) {
            const auto& lamp = lamps[k];
            // A DLL's SwitchLight / GM_LIGHT_ON; without one the .sd's Flags
            // as RTS runs a shape's lamps (0x4B0284): RUNNING burns,
            // NIGHT_AUTO by the light level (AutoWhenWorldLit, else at
            // night), NIGHT_ONLY never by day.
            bool on = out && k < out->internal_lights.size() && out->internal_lights[k] != 0;            if (!out) {
                const std::string lamp_flags = lower(lamp.flags);
                on = lamp_flags.find("running") != std::string::npos;
                if (lamp_flags.find("night_auto") != std::string::npos)
                    on = lamp.auto_when_world_lit > 0.0f ? world_lit_ <= lamp.auto_when_world_lit : night_;
                if (lamp_flags.find("night_only") != std::string::npos && !night_) on = false;
            }
            auto& level = lamp_level[k];
            // RTS steps a lamp with LightFade's first value both ways
            // (0x4B0284 reads +44 only; the second value, +48, is unused).
            const float time = lamp.fade[0];
            const float goal = on ? 1.0f : 0.0f;
            level = time <= 0.0f ? goal : goal > level ? (std::min)(goal, level + elapsed / time) : (std::max)(goal, level - elapsed / time);
            if (level <= 0.0f || interior_lights_.size() >= lamp_limit) continue;
            // The lamp as the DLL left it (its InternalLight: the ЭП2К's
            // switches and rheostats dim it by its colour, radius and cone
            // and move it); the .sd's without a DLL.
            const auto* spec = out && k < out->internal_light_specs.size() ? &out->internal_light_specs[k] : nullptr;
            const auto position = spec ? std::array<float, 3>{spec->position[0], spec->position[1], spec->position[2]} : lamp.position;
            const auto points_to = spec ? std::array<float, 3>{spec->points_to[0], spec->points_to[1], spec->points_to[2]} : lamp.points_to;
            const auto radius = spec ? std::array<float, 2>{spec->radius[0], spec->radius[1]} : lamp.radius;
            const float spot_exponent = spec ? spec->spot_exponent : lamp.spot_exponent;
            const std::uint32_t colour = spec ? spec->colour : lamp.colour;
            const glm::vec3 from{position[0], position[1], position[2]};
            glm::vec3 to{points_to[0], points_to[1], points_to[2]};
            if (glm::distance(from, to) < 1e-3f) to = from - glm::vec3{0.0f, 1.0f, 0.0f};
            const float reach = glm::distance(from, to);
            // Light space: z towards PointsTo, x along the car's x, y the third.
            const glm::vec3 z = glm::normalize(to - from);
            glm::vec3 x = glm::vec3{1.0f, 0.0f, 0.0f} - z * z.x;
            if (glm::length(x) < 1e-3f) x = glm::vec3{0.0f, 0.0f, 1.0f} - z * z.z;
            x = glm::normalize(x);
            const glm::vec3 y = glm::cross(z, x);
            glm::mat4 local{1.0f};
            local[0] = glm::vec4{x, 0.0f};
            local[1] = glm::vec4{y, 0.0f};
            local[2] = glm::vec4{z, 0.0f};
            local[3] = glm::vec4{from, 1.0f};
            const glm::mat4 world = body->transform * cab->placement() * local;
            const std::string flags = lower(lamp.flags);
            renderer::ModelExtraLight light;
            // RTS's packing (rts1.exe 0x4AEBEC): the kind (cone 4, sphere 2,
            // box 3) plus 32 for POSITIONAL, which lights a surface whatever
            // way it faces (the shader's normal term is for the others: the
            // 2ES6's desk lamps, all POSITIONAL, lit its upright gauges from
            // above at 0.3 until 2026-11-15); a cone's Size its Radius over
            // the reach as it is (not squared: RTS's cones are that much
            // wider than the Radius), a sphere's and a box's the Radius.
            const bool cone = flags.find("light_cone") != std::string::npos;
            const float kind = cone ? 4.0f : flags.find("light_sphere") != std::string::npos ? 2.0f : 3.0f;
            light.kind = kind + (flags.find("positional") != std::string::npos ? 32.0f : 0.0f);
            const float rx = (std::max)(radius[0], 0.01f), rz = (std::max)(radius[1] > 0.0f ? radius[1] : radius[0], 0.01f);
            light.size = cone ? glm::vec4{rx / reach, rz / reach, reach, lamp.source_radius} : glm::vec4{rx, rz, reach, lamp.source_radius};
            light.to_light = glm::inverse(world);
            light.direction = glm::normalize(glm::vec3{world[2]});
            light.spot_exponent = std::clamp(spot_exponent, 0.0f, 1.0f) * 128.0f;
            light.attenuation = glm::vec4{lamp.attenuation[0], lamp.attenuation[1], lamp.attenuation[2], 0.0f};
            const std::uint32_t c = colour;
            light.diffuse = glm::vec4{static_cast<float>((c >> 16) & 0xFFu) / 255.0f * level, static_cast<float>((c >> 8) & 0xFFu) / 255.0f * level,
                                      static_cast<float>(c & 0xFFu) / 255.0f * level, 1.0f};
            interior_lights_.push_back(light);
        }
    };
    if (const auto* cab = viewing_inside() ? engineer_cab() : nullptr; cab && engineer_car_ < unit.cars.size()) {
        add_lamps(cab, engineer_car_, lamp_level_, false);
    }
    update_neighbour_rooms(elapsed, eye);
    portal_eye_ = eye;
    for (const auto& room : neighbour_rooms_now_) {
        if (const auto* cab = car_cab(0, room.car, false)) add_lamps(cab, room.car, neighbour_lamp_levels_[unit.cars[room.car].key], true);
    }
    struct Beam {
        renderer::ModelExtraLight light;
        float distance{};
    };
    std::vector<Beam> beams;
    const simulation::LightWorld light_world{.night = night_, .world_lit = world_lit_, .weather = weather_};
    for (std::size_t u = 0; u < units_.size(); ++u) {
    auto& each = units_[u];
    if (!each.train->placed() || each.current.empty()) continue;
    const auto& states = each.train->cars();
    const auto kind = each.role == Role::driven ? simulation::TrainKind::player
                    : each.role == Role::ai      ? simulation::TrainKind::ai
                    : each.train->asleep()       ? simulation::TrainKind::static_train
                                                 : simulation::TrainKind::loose;
    bool reversed = false;
    if (const auto lead = each.train->leading_end(), front = each.train->front_end(); lead && front)
        reversed = lead->node() != front->node() || std::abs(lead->offset() - front->offset()) > 1e-3;
    for (std::size_t i = 0; i < each.cars.size() && i < states.size(); ++i) {
        auto& car = each.cars[i];
        const auto& lights = car.definition->lights;
        if (lights.empty()) continue;
        // Far trains' lights are not worked out (RTS: only cars in sight).
        if (u != 0 && i < each.current.size() && glm::distance(local(each.current[i].front), eye) > 3000.0f) continue;
        // A remote train's lights are only what its owner sent, also one
        // that was ours: its DLLs stop where they were given away, and their
        // last lights stayed lit over the new owner's (2026-11-29).
        const auto* out = !each.remote && dll_car(u, i) ? dll_output(u, i) : nullptr;
        const bool engine = car.definition->engine.has_value();
        std::vector<bool> wanted;
        auto& car_lights = lights_of(car);
        if (each.remote) {
            for (const auto lit : car_lights.sent) wanted.push_back(lit != 0);
        } else if (!out) {
            wanted = simulation::car_lights(*car.definition, i, each.cars.size(), kind, reversed, engine && car.cold, light_world);
        }
        car_lights.runners.resize(lights.size());
        const auto body = body_pose(each, i, !(u == 0 && viewing_inside() && i == engineer_car_));
        for (std::size_t k = 0; k < lights.size(); ++k) {
            const auto& light = lights[k];
            const std::uint32_t flags = out && k < out->light_flags.size() ? out->light_flags[k] : 0u;
            const bool held = held_light_type_ == car.definition && held_light_ == k && !light.states.empty();
            const bool on = held || (!light.states.empty() && (out ? (flags & 9u) != 0 : (k < wanted.size() && wanted[k])));
            auto& runner = car_lights.runners[k];
            runner.step(light, on, elapsed);
            if (held) {
                // The inspector's: full on in its State, at once (paused too).
                runner.level = 1.0f;
                runner.state = (std::min)(held_light_state_, light.states.size() - 1);
            }
            if (car_lights.lit.size() != lights.size()) car_lights.lit.assign(lights.size(), 0);
            car_lights.lit[k] = on ? 1 : 0;
            const float level = runner.level;
            if (level <= 0.0f || !body) continue;
            const auto& s = light.states[(std::min)(runner.state, light.states.size() - 1)];
            const glm::mat4 world = body->transform * car_light_local(light, s, (flags & 16u) != 0);
            const glm::vec3 at{world[3]};
            const glm::vec3 forward = glm::normalize(glm::vec3{world[2]});
            // Its colour, in its temperature's hue when one is given (openRTS's ORTSKelvin).
            std::uint32_t argb = s.colour;
            if (light.kelvin > 0.0f) {
                const auto tinted = renderer::kelvin_tint({static_cast<float>((argb >> 16) & 0xFFu) / 255.0f,
                                                           static_cast<float>((argb >> 8) & 0xFFu) / 255.0f,
                                                           static_cast<float>(argb & 0xFFu) / 255.0f},
                                                          light.kelvin);
                const auto byte = [](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
                argb = (argb & 0xFF000000u) | byte(tinted.x) << 16 | byte(tinted.y) << 8 | byte(tinted.z);
            }
            const float r = static_cast<float>((argb >> 16) & 0xFFu) / 255.0f, g = static_cast<float>((argb >> 8) & 0xFFu) / 255.0f,
                        b = static_cast<float>(argb & 0xFFu) / 255.0f, a = static_cast<float>(argb >> 24) / 255.0f;
            if (light.type == 0) {
                if (glm::dot(eye - at, forward) <= 0.0f || s.radius <= 0.0f) continue; // a lamp is seen from its front
                LightGlow glow;
                glow.sprite.position = at;
                glow.sprite.radius = s.radius;
                const auto alpha = static_cast<std::uint32_t>(std::clamp(a * level, 0.0f, 1.0f) * 255.0f);
                glow.sprite.colour = alpha << 24 | (argb & 0xFFu) << 16 | (argb & 0xFF00u) | ((argb >> 16) & 0xFFu);
                glow.sprite.axis_x = glm::normalize(glm::vec3{world[0]});
                glow.sprite.axis_y = glm::normalize(glm::vec3{world[1]});
                // openRTS: far off a lamp (a buffer light, a route board's
                // glyph) is smaller than a pixel. MSAA's four samples caught
                // it now and then, averaged; with one sample a pixel it fell
                // between the pixels' centres and went out. At least 1.5
                // pixels (half size; 3 across, so seen at a slant too), its
                // light spread over them: as bright on the whole as it is.
                glow.sprite.min_pixels = 1.5f;
                glow.sprite.spread_light = 1.0f;
                // RTS's lamp quad (GLOBAL\SHADERS\lamp.vert) has u 0 at its +x:
                // a quad turned along the beam (the ED9M's searchlight cone,
                // lights 14..19, Azimuth +-90) is bright at the lamp, not at
                // its far end.
                glow.sprite.uv = {1.0f, 0.0f, 0.0f, 1.0f};
                if (!light.texture.empty()) {
                    if (auto path = core::VirtualPath::parse("TRAINS/TRAINSET/" + light.texture)) glow.texture = *path;
                } else if (auto path = core::VirtualPath::parse("GLOBAL/TEXTURES/liteglow.ace")) {
                    // No LightTexture: RTS's (and MSTS's) default glow, a
                    // bright point with soft rays, not the built-in disc: a
                    // lamp of radius 1 m by a bogie (the ChS7's, 2ES6's
                    // bogie lights) was drawn a solid disc over the wheels.
                    glow.texture = *path;
                }
                light_glows_.push_back(std::move(glow));
                continue;
            }
            if (s.radius <= 0.0f) continue;
            Beam beam;
            beam.light.diffuse = glm::vec4{r * level, g * level, b * level, 1.0f};
            beam.light.to_light = glm::inverse(world);
            beam.light.direction = forward;
            const float spread = std::tan(glm::radians(std::clamp(s.angle, 0.5f, 89.0f)));
            beam.light.size = glm::vec4{spread, spread, s.radius, s.source_radius};
            beam.light.kind = static_cast<float>(light.type);
            beam.light.spot_exponent = light.spot_exponent;
            beam.light.attenuation = glm::vec4{light.attenuation[0], light.attenuation[1], light.attenuation[2], 0.0f};
            // openRTS's photometric light (the experimental path), faded as the rest.
            const auto photometric = renderer::photometric_light(light.candela, light.lumens, light.kelvin,
                                                                 glm::radians(std::clamp(s.angle, 0.5f, 89.0f)),
                                                                 glm::pow(glm::vec3{r, g, b}, glm::vec3{2.2f}));
            beam.light.photometric = glm::vec4{glm::vec3{photometric} * level, photometric.w};
            // openRTS: a short light source the content puts well off the
            // car is a buffer light's pool for RTS's lighting, not a lamp; it
            // lights surfaces as in RTS, but its beam is not seen in the
            // falling snow or rain (the VL80s' "луч БФ", reach 10 m, at
            // 4.9 m high and 6 m ahead of its cab: two cones above the
            // headlight, testers 2026-12-05). RTS has no lit air. Across
            // TRAINSET the type 1 lights off the car reach 10..15 m (buffer
            // lights, 3200) or 90..300 m (headlights put ahead, 3900, kept).
            if (const auto& d = *car.definition; d.length > 0.0f && s.radius < 30.0f) {
                constexpr float margin = 1.0f;
                beam.light.in_air = std::abs(s.position[2]) <= 0.5f * d.length + margin
                                 && (d.width <= 0.0f || std::abs(s.position[0]) <= 0.5f * d.width + margin)
                                 && (d.height <= 0.0f || s.position[1] <= d.height + margin);
            }
            beam.distance = glm::distance(eye, at);
            beams.push_back(beam);
        }
    }
    }
    {
        std::vector<renderer::ModelExtraLight> arc_lights;
        std::vector<float> arc_distances;
        update_arcs(elapsed, eye, arc_lights, arc_distances);
        for (std::size_t k = 0; k < arc_lights.size(); ++k) beams.push_back({arc_lights[k], arc_distances[k]});
    }
    std::sort(beams.begin(), beams.end(), [](const Beam& x, const Beam& y) { return x.distance < y.distance; });
    // RTS's shaders take the nearest nine; openRTS's clustered lights take
    // many more (testers: a standing train's wagons' lamps went out), the
    // per-object rings keep their own capacity.
    constexpr std::size_t beam_limit = 64;
    for (std::size_t k = 0; k < beams.size() && k < beam_limit; ++k) light_beams_.push_back(beams[k].light);
}

// openRTS's pantograph arcs (pantograph_arcs.hpp). Each pantograph's head
// meets the wire over its head's place along the car when up (its highest
// PANTOGRAPH node at the last frame), at the contact wire's height (6.25 m
// over the rails, which the shapes stand on); a roof switch moved on a
// pantograph's channel has none.
// At the wire: its animation at its top (as pantographs_up takes it),
// without one what is wanted up. Live: the line's voltage at the car (none
// modelled: live).
void TrainView::update_arcs(const float elapsed, const glm::vec3& eye, std::vector<renderer::ModelExtraLight>& lights,
                            std::vector<float>& distances) {
    constexpr float wire_height = 6.25f;
    std::vector<ArcPantograph> pantographs;
    for (std::size_t u = 0; u < units_.size(); ++u) {
        auto& unit = units_[u];
        if (!unit.train || !unit.train->placed() || unit.current.empty()) continue;
        const auto& states = unit.train->cars();
        if (states.empty()) continue;
        const auto head = pose(unit, 0).front, tail = pose(unit, states.size() - 1).rear;
        if (glm::distance(head, eye) > 1500.0f && glm::distance(tail, eye) > 1500.0f) continue;
        // The way it runs: towards the train front, or back.
        glm::vec3 way = head - tail;
        if (glm::length(way) < 1e-3f) way = {0.0f, 0.0f, 1.0f};
        way = glm::normalize(way) * (unit.train->speed() < -0.1 ? -1.0f : 1.0f);
        const std::size_t first = pantographs.size();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            const auto& car = unit.cars[i];
            const auto* engine = car.definition && car.definition->engine ? &*car.definition->engine : nullptr;
            if (!engine || engine->kind != formats::EngineKind::electric || car.pantograph_nodes.empty()) continue;
            const auto body = body_pose(unit, i);
            if (!body) continue;
            const auto& pantos = pantographs_of(car);
            const bool animated = car.pantograph_frames >= 2;
            std::uint8_t numbers = 0;
            for (const auto& [node, number] : car.pantograph_nodes) numbers |= static_cast<std::uint8_t>(1u << (number - 1u));
            for (std::uint8_t n = 1; n <= simulation::pantograph_count; ++n) {
                const auto bit = static_cast<std::uint8_t>(1u << (n - 1u));
                if (!(numbers & bit) || !(car.pantograph_wire & bit)) continue;
                ArcPantograph p;
                p.key = car.key * 8u + n;
                p.position = glm::vec3{body->transform * glm::vec4{0.0f, wire_height, car.pantograph_head_z[n - 1u], 1.0f}};
                p.contact = animated ? pantos.rise[n - 1u] >= 0.99f : (pantos.wanted & bit) != 0;
                p.live = states[i].line_voltage != 0.0f;
                p.speed = static_cast<float>(std::abs(unit.train->speed()));
                p.ac = states[i].line_frequency > 0.0f;
                p.back = -way;
                pantographs.push_back(p);
            }
        }
        // The train's first raised one the way it runs.
        std::size_t lead = SIZE_MAX;
        float most = -1e30f;
        for (std::size_t k = first; k < pantographs.size(); ++k) {
            if (!pantographs[k].contact) continue;
            const float along = glm::dot(pantographs[k].position, way);
            if (along > most) {
                most = along;
                lead = k;
            }
        }
        if (lead != SIZE_MAX) pantographs[lead].leading = true;
    }
    // Ice on the wire: winter, or snow falling.
    arcs_.update(elapsed, pantographs, season_ == 3 || weather_ == 1);
    for (const auto& s : arcs_.started()) arc_sounds_.push_back(s);
    if (arc_sounds_.size() > 32) arc_sounds_.erase(arc_sounds_.begin(), arc_sounds_.end() - 32);
    arc_strips_.clear();
    // The thread's light in the frame's encoding (gamma 2.2), blue-white, HDR.
    const glm::vec3 encoded = glm::pow(glm::vec3{0.75f, 0.85f, 1.0f}, glm::vec3{1.0f / 2.2f});
    for (const auto& arc : arcs_.arcs()) {
        const float level = arc.level * arc.size;
        // The thread: its pieces, a core of a few pixels in a halo.
        for (std::size_t k = 0; k + 1 < arc.path.size(); ++k) {
            renderer::LightningStrip strip;
            strip.a = arc.path[k];
            strip.b = arc.path[k + 1];
            strip.width = 1.2f + 1.8f * level;
            const float core = 6.0f * level;
            strip.light_a = glm::vec4{encoded * core, 1.0f};
            strip.light_b = glm::vec4{encoded * core, 1.0f};
            arc_strips_.push_back(strip);
        }
        // A soft glow round it.
        LightGlow glow;
        glow.sprite.position = arc.path.empty() ? arc.position : (arc.path.front() + arc.path.back()) * 0.5f;
        glow.sprite.radius = 0.12f + 0.25f * level;
        const auto alpha = static_cast<std::uint32_t>(std::clamp(level * 0.6f, 0.0f, 1.0f) * 255.0f);
        glow.sprite.colour = alpha << 24 | 0xFFu << 16 | 0xF0u << 8 | 0xE0u; // 0xAABBGGRR: blue-white
        glow.sprite.spread_light = 1.0f;
        light_glows_.push_back(glow);
        // Its light round it: a sphere, lighting whatever way a surface faces.
        renderer::ModelExtraLight light;
        const float reach = 6.0f + 14.0f * level;
        light.kind = 2.0f + 32.0f;
        light.size = glm::vec4{reach, reach, reach, 0.1f};
        glm::mat4 at{1.0f};
        at[3] = glm::vec4{arc.position, 1.0f};
        light.to_light = glm::inverse(at);
        light.direction = {0.0f, -1.0f, 0.0f};
        light.attenuation = glm::vec4{1.0f, 0.0f, 0.0f, 0.0f};
        light.diffuse = glm::vec4{2.2f * level, 2.5f * level, 3.0f * level, 1.0f};
        lights.push_back(light);
        distances.push_back(glm::distance(eye, arc.position));
    }
}

// The arcs' sounds: a snap as each strikes, and while it burns (longer than
// a spark) its buzz looping at it, cut off as it goes out. The content's
// SOUND/OPENRTS/PANTOGRAPH/arc_snap.wav and arc_buzz.wav (a mod's) when
// there, else made here; the pitch a little different each time. Off in
// the sound settings (SoundExtras::pantograph_arcs): none, the burning
// ones' buzz cut off at once.
void TrainView::play_arcs(audio::AudioEngine& sound) {
    if (!sound_extras().pantograph_arcs) {
        for (const auto& [id, voice] : arc_voices_) sound.stop(voice);
        arc_voices_.clear();
        arc_sounds_.clear();
        return;
    }
    if (!arc_clip_tried_) {
        arc_clip_tried_ = true;
        const auto content = [&](const char* file) -> std::shared_ptr<const audio::AudioClip> {
            const auto path = core::VirtualPath::parse(std::string("SOUND/OPENRTS/PANTOGRAPH/") + file);
            return path && vfs_ && bank_ && assets::exists(*vfs_, *path) ? bank_->get(*path) : nullptr;
        };
        arc_snap_ = content("arc_snap.wav");
        if (!arc_snap_) arc_snap_ = make_arc_snap();
        arc_buzz_dc_ = arc_buzz_ac_ = content("arc_buzz.wav");
        if (!arc_buzz_dc_) {
            arc_buzz_dc_ = make_arc_buzz(false);
            arc_buzz_ac_ = make_arc_buzz(true);
        }
    }
    // The mixer's category: the train of the pantograph (its key: the car's * 8 + its number).
    const auto category_of = [&](const std::uint64_t key) {
        for (std::size_t u = 0; u < units_.size(); ++u)
            for (const auto& car : units_[u].cars)
                if (key / 8u == car.key) return sound_category(units_[u], u);
        return audio::SoundCategory::other_trains;
    };
    // Its car's velocity (the Doppler shift; standing when it is gone).
    const auto velocity_of = [&](const std::uint64_t key) {
        for (const auto& unit : units_)
            for (std::size_t i = 0; i < unit.cars.size(); ++i)
                if (key / 8u == unit.cars[i].key) return car_velocity(unit, i);
        return glm::vec3{0.0f};
    };
    std::uint32_t salt = 0;
    for (const auto& s : arc_sounds_) {
        const float pitch = 0.85f + 0.3f * static_cast<float>((s.id * 2654435761u + ++salt * 40503u) % 1000u) / 1000.0f;
        const auto category = category_of(s.key);
        if (const auto voice = sound.play(arc_snap_, audio::VoicePlayback::once, audio::VoiceSpace::positional)) {
            sound.set_category(voice, category);
            sound.set_velocity(voice, velocity_of(s.key));
            sound.set(voice, (0.5f + 0.5f * s.size) * outside_gain_, pitch, s.position);
        }
        if (s.length > 0.1f) {
            if (const auto voice = sound.play(s.ac ? arc_buzz_ac_ : arc_buzz_dc_, audio::VoicePlayback::loop, audio::VoiceSpace::positional)) {
                sound.set_category(voice, category);
                arc_voices_[s.id] = voice;
            }
        }
    }
    arc_sounds_.clear();
    // The buzzes burning follow their arcs (louder the brighter); out with them.
    std::unordered_map<std::uint64_t, const PantographArc*> burning;
    for (const auto& arc : arcs_.arcs()) burning[arc.id] = &arc;
    for (auto it = arc_voices_.begin(); it != arc_voices_.end();) {
        const auto found = burning.find(it->first);
        if (found == burning.end()) {
            sound.stop(it->second);
            it = arc_voices_.erase(it);
            continue;
        }
        const auto& arc = *found->second;
        sound.set_velocity(it->second, velocity_of(arc.key));
        sound.set(it->second, (0.35f + 0.5f * arc.level) * arc.size * outside_gain_, 1.0f, arc.position);
        ++it;
    }
}

// A car of the driven train standing the other way round from the cab the
// engineer drives from (its Flags' flip, and the cab's own facing): its
// GlobalID 1 / 2 doors are on the cab's left / right.
bool TrainView::door_side_turned(const Car& car) const {
    if (units_.empty() || cab_car_ >= units_.front().cars.size()) return car.flipped;
    const bool cab_facing = units_.front().cars[cab_car_].flipped != (cab_ && cab_->turned());
    return car.flipped != cab_facing;
}

// RTS 0x4F5B34: a slipping axle's wheels turn 2 pi x its force over the
// adhesion per second faster than the run, and 0.1 rad a frame more (3 rad/s
// at RTS's 30 frames a second).
void TrainView::spin_slipping_wheels(const float elapsed) {
    constexpr float two_pi = 6.28318531f;
    constexpr float frame_spin = 3.0f;
    for (auto& unit : units_) {
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            const auto bits = states[i].wheelslip;
            if (bits == 0) continue;
            auto& car = unit.cars[i];
            car.wheel_spin.resize(car.wheels.size(), 0.0f);
            for (std::size_t w = 0; w < car.wheel_spin.size() && w < 32; ++w) {
                if ((bits & (1u << w)) == 0) continue;
                const float ratio = w < states[i].slip_ratio.size() ? states[i].slip_ratio[w] : 1.0f;
                const float way = ratio < 0.0f ? -1.0f : 1.0f;
                car.wheel_spin[w] = std::fmod(car.wheel_spin[w] + (two_pi * ratio + frame_spin * way) * elapsed, two_pi);
            }
        }
    }
}

void TrainView::update_exterior_doors(const float elapsed) {
    // A helper: the engineer's train's doors by their GlobalID (GM_DOOR_OPEN
    // opens a group in every car, as RTS), from the cabs the engineer sends
    // him (testers 2026-11-21: the helper's doors stayed shut).
    std::set<std::uint32_t> helper_groups;
    const Unit* helped = helping_ ? find_unit(helping_) : nullptr;
    if (helped) {
        for (const auto& [car_index, o] : helper_outputs_) {
            if (car_index >= helped->cars.size()) continue;
            const auto& groups = doors_of(helped->cars[car_index]).groups;
            for (std::size_t k = 0; k < groups.size() && k < o.doors.size(); ++k)
                if (groups[k] != 0 && o.doors[k].set_state != 0) helper_groups.insert(groups[k]);
        }
    }
    for (std::size_t u = 0; u < units_.size(); ++u) {
        auto& unit = units_[u];
        const bool helped_train = helped && &unit == helped;
        for (std::size_t i = 0; i < unit.cars.size(); ++i) {
            auto& car = unit.cars[i];
            auto& car_doors = doors_of(car);
            if (car_doors.doors.empty()) continue;
            const auto* out = dll_output(u, i);
            CabView* cab = u == 0 && i == cab_car_ ? cab_.get() : u == 0 && i == engineer_car_ ? visit_cab_.get() : nullptr;
            // A cab he left (or stood at) keeps its doors; they move on here.
            if (!cab) {
                if (const auto kept = board_cabs_.find(car.key); kept != board_cabs_.end() && kept->second) {
                    cab = kept->second.get();
                    cab->poll();
                    cab->step_doors(elapsed);
                }
            } else if (!(u == 0 && i == engineer_car_ && engineer_.inside())) {
                // His own cab while he is outside it (on its walkways): the
                // engineer's update does not move them.
                cab->poll();
                cab->step_doors(elapsed);
            }
            // The train's doors of a GlobalID in this car (GM_DOOR_OPEN / CLOSE).
            const auto group_open = [&](const std::uint32_t group) {
                if (unit.remote && group >= 1 && group <= 8) return car_doors.group_sent_open(group);
                if (!out && helped_train) return group != 0 && helper_groups.contains(group);
                if (!out || group == 0) return false;
                for (std::size_t k = 0; k < car_doors.groups.size() && k < out->doors.size(); ++k)
                    if (car_doors.groups[k] == group && out->doors[k].set_state != 0) return true;
                return false;
            };
            // The passenger doors seen from inside (the cab's or salon's
            // InteriorDoors with a GlobalID) open with the train's doors.
            if (cab) {
                const auto& doors = cab->description().doors;
                for (std::size_t j = 0; j < doors.size(); ++j)
                    if (doors[j].global_id != 0) cab->set_door(j, group_open(doors[j].global_id));
            }
            for (std::size_t k = 0; k < car_doors.doors.size(); ++k) {
                const auto& door = car_doors.doors[k];
                bool target = false;
                bool decided = false;
                if (cab && door.group == 0) {
                    // A door the engineer works (the cab's DOOR_1 / DOOR_2): the
                    // cab's door of the same name.
                    const auto& doors = cab->description().doors;
                    for (std::size_t j = 0; j < doors.size(); ++j) {
                        if (lower(doors[j].name) != lower(door.name) || !cab->door_animated(j) || doors[j].global_id != 0) continue;
                        target = cab->door_open(j);
                        decided = true;
                        break;
                    }
                }
                if (!decided && door.wanted) {
                    target = *door.wanted;
                    decided = true;
                }
                // Another computer's train: its doors as its owner sends them (0x45FC).
                if (!decided && unit.remote && door.group >= 1 && door.group <= 8) {
                    target = car_doors.group_sent_open(door.group);
                    decided = true;
                }
                if (!decided && out && door.index < out->doors.size()) target = out->doors[door.index].set_state != 0;
                if (!decided && !out && helped_train && door.group != 0) target = helper_groups.contains(door.group);
                // The driven train without a DLL: the Y / U keys (GlobalID 2
                // left, 1 right, as the cab sees them; a car turned the other
                // way has them swapped).
                if (!decided && !out && u == 0 && !legacy_ && !native_ && (door.group == 1 || door.group == 2))
                    target = doors_open_[(door.group == 1) != door_side_turned(car) ? 0 : 1];
                car_doors.step(k, target, elapsed);
            }
        }
    }
}

void TrainView::update_pantographs(const float elapsed) {
    for (std::size_t u = 0; u < units_.size(); ++u) {
        auto& unit = units_[u];
        const auto& states = unit.train->cars();
        const bool working = unit.role != Role::standing && !unit.train->asleep();
        const double speed = std::abs(unit.train->speed());
        // The train runs with its rear leading (RTS train +4 bit 0x80).
        bool reversed = false;
        if (const auto lead = unit.train->leading_end(), front = unit.train->front_end(); lead && front)
            reversed = lead->node() != front->node() || std::abs(lead->offset() - front->offset()) > 1e-3;
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            auto& car = unit.cars[i];
            // The wanted pantographs are worked out for every car, a shape
            // without their animation too: the network sends them.
            if (!car.definition) continue;
            auto& pantos = pantographs_of(car);
            const auto* engine = car.definition->engine ? &*car.definition->engine : nullptr;
            const auto* out = dll_car(u, i) ? dll_output(u, i) : nullptr;
            const bool plugin = u == 0 && native_ && i == native_car_;
            // A DLL's pantographs are as it raises them. ExcludePantograph
            // is no mask on them, with a DLL or without: RTS leaves the
            // excluded parts out when it loads the shape (fit_shapes,
            // 0x4F0BC8; reverse/train-dll.md 16). As a mask on the numbers
            // by place (v0.33.4) the ВЛ80Т's and ВЛ80С's sections raised
            // none (testers 2026-11-21).
            if (unit.remote) {
                pantos.wanted = pantos.sent;
            } else if (out) {
                pantos.wanted = out->panto_raised;
            } else if (plugin) {
                pantos.wanted = static_cast<std::uint8_t>(native_->outputs().pantographs);
            } else if (engine && engine->kind == formats::EngineKind::electric && working && !car.cold && !(u == 0 && pantographs_down_)) {
                std::uint8_t main = 1, second = 2;
                if (unit.role == Role::ai) {
                    // RTS's AI trains (0x424488): pantograph 1 unless the car
                    // is turned or the train runs reversed (it compares bit 0
                    // with bit 0x80, so both together give 2 as well).
                    if (states[i].flipped || reversed) std::swap(main, second);
                } else {
                    // The driven train: the rear pantograph by the direction
                    // of travel (the train front when standing), in the car's
                    // own axes.
                    float lowest = 1e9f, highest = -1e9f;
                    std::uint8_t rear = 1, front = 1;
                    for (const auto& [node, number] : car.pantograph_nodes) {
                        const float z = car.pantograph_z[number - 1u];
                        if (z < lowest) { lowest = z; rear = number; }
                        if (z > highest) { highest = z; front = number; }
                    }
                    const bool backward = unit.train->speed() < -0.1;
                    const bool towards_shape_front = backward == states[i].flipped;
                    const std::uint8_t used = towards_shape_front ? rear : front;
                    main = static_cast<std::uint8_t>(1u << (used - 1u));
                    second = static_cast<std::uint8_t>(1u << ((used == rear ? front : rear) - 1u));
                    if (second == main) second = 0;
                }
                std::uint8_t raised = main;
                // RaiseSecondPantoWhenSpeedBelow, LowerPantoOnStop (an AI
                // train standing at a stop: its waiting point; PROBABLE),
                // AlwaysUsePanto (0x424488; ExcludePantograph is the shape's,
                // above).
                if (engine->raise_second_panto_below > 0.0f && speed < engine->raise_second_panto_below) raised |= second;
                if (unit.role == Role::ai && engine->lower_panto_on_stop && speed < 0.1 && unit.wait_left > 0.0f)
                    raised = static_cast<std::uint8_t>(raised & ~engine->lower_panto_on_stop);
                raised |= engine->always_use_panto;
                pantos.wanted = raised;
            } else {
                pantos.wanted = 0;
            }
            // Without a DLL the pantographs sound as MSTS scripts expect:
            // 45 / 46 the first up / down, 66 / 67 the second.
            if (!out && pantos.wanted != pantos.heard) {
                for (std::uint8_t n = 0; n < 2; ++n) {
                    const bool was = (pantos.heard >> n) & 1u, now = (pantos.wanted >> n) & 1u;
                    if (was == now) continue;
                    const std::uint32_t trigger = n == 0 ? (now ? 45u : 46u) : (now ? 66u : 67u);
                    sounds_of(car).triggers.push_back(trigger);
                    if (u == 0 && i == cab_car_) sounds_of(car).cab_triggers.push_back(trigger);
                }
                pantos.heard = pantos.wanted;
            }
            // They rise only with an animation to rise by (pantographs_up).
            if (car.pantograph_nodes.empty() || car.pantograph_frames < 2) continue;
            // PantographRaiseTime (default 3 s).
            pantos.step(elapsed, car.definition->pantograph_raise_time);
        }
    }
}

// The listener's room in the engineer's cab or salon and how much of the
// outside reaches it (RTS 0x44AB7C: 0x51434C, then 0x5143DC to the open air).
// RTS takes the player's position in the car; openRTS the camera's.
void TrainView::update_listener(const ViewerCamera& camera) {
    listener_cab_ = nullptr;
    listener_room_ = audio::InteriorAcoustics::outside;
    outside_gain_ = 1.0f;
    if (viewing_inside() && !units_.empty() && engineer_car_ < units_.front().cars.size()) {
        const auto* cab = engineer_cab();
        if (cab && !cab->acoustics().empty()) {
            if (const auto body = body_pose(units_.front(), engineer_car_, false)) {
                const glm::mat4 to_cab = glm::inverse(body->transform * cab->placement());
                listener_local_ = glm::vec3(to_cab * glm::vec4(camera.eye(), 1.0f));
                listener_room_ = cab->acoustics().room_at(listener_local_.x, listener_local_.z);
                outside_gain_ = cab->sound_transmission(listener_room_, audio::InteriorAcoustics::outside);
                listener_cab_ = cab;
            }
        }
    }
    if (listener_room_ != traced_room_ && sound_trace()) {
        traced_room_ = listener_room_;
        std::fprintf(stderr, "[sound] listener room %d at (%.2f %.2f %.2f), outside heard %.2f\n", listener_room_, listener_local_.x,
                     listener_local_.y, listener_local_.z, outside_gain_);
    }
}

// The cabs' door and window sounds (CabView::take_sounds) to every sound of
// their car, as RTS's 0x46AF1C: the exterior script, the cab script and each
// library's.
void TrainView::post_cab_sounds() {
    const auto post = [this](Car& car, const std::vector<std::uint32_t>& codes) {
        if (codes.empty()) return;
        auto& sounds = sounds_of(car);
        sounds.triggers.insert(sounds.triggers.end(), codes.begin(), codes.end());
        sounds.cab_triggers.insert(sounds.cab_triggers.end(), codes.begin(), codes.end());
        std::size_t libraries = 0;
        for (const auto& aux : car.aux_sounds) libraries = (std::max)(libraries, aux.library + 1);
        if (sounds.aux_triggers.size() < libraries) sounds.aux_triggers.resize(libraries);
        for (auto& pending : sounds.aux_triggers) pending.insert(pending.end(), codes.begin(), codes.end());
    };
    const auto find_car = [&](const std::uint32_t key) -> Car* {
        for (auto& unit : units_)
            for (auto& car : unit.cars)
                if (car.key == key) return &car;
        return nullptr;
    };
    if (!units_.empty()) {
        auto& cars = units_.front().cars;
        if (cab_ && cab_car_ < cars.size()) post(cars[cab_car_], cab_->take_sounds());
        if (visit_cab_ && engineer_car_ < cars.size()) post(cars[engineer_car_], visit_cab_->take_sounds());
    }
    for (auto& [key, cab] : board_cabs_) {
        if (!cab) continue;
        auto codes = cab->take_sounds();
        if (auto* car = find_car(key)) post(*car, codes);
    }
}

float TrainView::flat_uniform(const float low, const float high) {
    flat_random_ = flat_random_ * 1664525u + 1013904223u;
    return low + (high - low) * static_cast<float>(flat_random_ >> 8) / static_cast<float>(1u << 24);
}

void TrainView::play_wheel_flats(audio::AudioEngine& sound) {
    if (!flat_clips_tried_) {
        flat_clips_tried_ = true;
        for (const char* name : {"ra_euro_joint", "mp_joint"}) {
            for (int k = 1; k <= 12; ++k) {
                const auto path = core::VirtualPath::parse("SOUND/" + std::string(name) + std::to_string(k) + ".wav");
                if (!path || !assets::exists(*vfs_, *path)) continue;
                if (auto clip = bank_->get(*path)) flat_clips_.push_back(std::move(clip));
            }
            if (!flat_clips_.empty()) break;
        }
        std::cout << trf("wheel flats: %zu knocks found", flat_clips_.size()) << std::endl;
    }
    for (std::size_t u = 0; u < units_.size(); ++u) {
        auto& unit = units_[u];
        const auto& states = unit.train->cars();
        for (std::size_t i = 0; i < unit.cars.size() && i < states.size(); ++i) {
            auto& car = unit.cars[i];
            if (sounds_of(car).flats.empty()) continue;
            const auto flats = std::exchange(sounds_of(car).flats, {});
            if (flat_clips_.empty() || i >= unit.current.size()) continue;
            const auto here = pose(unit, i);
            const float kmh = std::abs(states[i].velocity) * 3.6f;
            // The blow grows to some 40 km/h, then the wheel flies over the
            // flat more and more; deeper, louder.
            const float speed = std::pow((std::min)(kmh / 40.0f, 1.0f), 0.8f) * (kmh <= 80.0f ? 1.0f : (std::max)(0.8f, 1.0f - (kmh - 80.0f) / 200.0f));
            for (const auto& [bogie, depth] : flats) {
                // The bogie's place: its own front is the train's rear in a turned car.
                const bool train_front = (bogie == 0) != states[i].flipped;
                const glm::vec3 at = (train_front ? here.front : here.rear) + glm::vec3{0.0f, 0.5f, 0.0f};
                const float level = speed * (std::min)(depth / 2.0f, 1.5f) * flat_uniform(0.75f, 1.1f) * (viewing_inside() ? outside_gain_ : 1.0f);
                if (level < 0.01f) continue;
                const auto& clip = flat_clips_[static_cast<std::size_t>(flat_uniform(0.0f, static_cast<float>(flat_clips_.size()) - 0.001f))];
                if (const auto voice = sound.play(clip, audio::VoicePlayback::once, audio::VoiceSpace::positional)) {
                    sound.set_category(voice, sound_category(unit, u));
                    sound.set_velocity(voice, car_velocity(unit, i));
                    sound.set(voice, 0.9f * level, flat_uniform(0.94f, 1.06f), at);
                }
            }
        }
    }
}

void TrainView::update_sound(const float elapsed, const ViewerCamera& camera, audio::AudioEngine& sound) {
    OPENRTS_ZONE("trains: sound");
    // The listener where the camera is this frame, before the voices are
    // set: the Doppler shift is reckoned as they are (the viewer set it
    // after the scene, a frame behind: 0.5 m at 100 km/h, a percent of
    // pitch by the frames' times; testers 2026-12-05).
    sound.set_listener(camera.eye(), camera.forward(), listener_velocity());
    for (auto& gone : retired_sounds_) gone->stop(sound);
    retired_sounds_.clear();
    if (!bank_) bank_ = std::make_unique<audio::SoundBank>(vfs_);
    // The DLLs' variables as they are now (a cab entered, a switch worked
    // since the step: as before, every frame).
    take_sound_variables();
    play_wheel_flats(sound);
    // First every car's script, group and clips, then the updates: a car
    // loading its clips must not delay the cars after it while the ones
    // before it already play (identical loops a fraction of a second apart
    // sound like an echo).
    std::uint32_t seed = 0;
    for (std::size_t u = 0; u < units_.size(); ++u) {
    auto& unit = units_[u];
    const auto& states = unit.train->cars();
    // RTS: the player's train plays group 7 of each script, other trains
    // the first group numbered 5 or 0 (none: that car is silent).
    const auto unit_owner = aboard(unit, u) ? formats::SoundOwner::player_train : formats::SoundOwner::train;
    for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i, ++seed) {
        auto& car = unit.cars[i];
        // Another player's train (network): RTS gives its cars their sound
        // when it loads them (0x4F0BC8, train kind 2 + 0x10000): an engine
        // neither cold nor AI as the player's own (group 7, else the first),
        // a cold one and a wagon their file's own (group 0 only).
        // openRTS (testers 2026-12-10: in RTS they are heard): a wagon as
        // another train's (group 5 or 0), not RTS's kind 0 (group 0 only),
        // which left the cars whose script has group 5 alone (260 on
        // mdd_zvukvag's vnesh.sms) silent. A TRAFFIC train the server drives
        // as a traffic train here: as a player's, its engines' group 7
        // waited for an owner's variables nobody sent (only the wheels were
        // heard). Decided when the sound is made, and again when the train
        // becomes or stops being the server's TRAFFIC.
        auto owner = unit_owner;
        if (unit.remote) {
            const bool engine = car.definition && car.definition->engine;
            if (unit.remote_traffic)
                owner = formats::SoundOwner::train;
            else if (car.sound_owner && !car.sound_traffic)
                owner = *car.sound_owner;
            else
                owner = !engine ? formats::SoundOwner::train : car.cold ? formats::SoundOwner::car : formats::SoundOwner::player_train;
        }
        if (!car.script_tried && !car.definition->sound.empty()) {
            car.script_tried = true;
            // Wagon sounds: <wagon folder>/SOUND/<file>, then the global SOUND.
            const auto base = "TRAINS/TRAINSET/" + car.folder + "/SOUND";
            std::vector<core::VirtualPath> candidates;
            if (auto folder = core::VirtualPath::parse(base)) {
                if (auto path = folder->resolve(car.definition->sound)) candidates.push_back(*path);
            }
            if (auto global = core::VirtualPath::parse("SOUND")->resolve(car.definition->sound)) candidates.push_back(*global);
            for (const auto& candidate : candidates) {
                if (!assets::exists(*vfs_, candidate)) continue;
                auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*vfs_, candidate));
                if (!script->ok()) {
                    std::cout << trf("sound script %s: %s", candidate.str().c_str(), script->error.c_str()) << std::endl;
                    break;
                }
                car.script = script;
                car.script_path = candidate;
                break;
            }
        }
        if (car.script && car.sound_owner != owner) {
            // New, or the train became / stopped being the player's.
            if (car.sound) car.sound->stop(sound);
            car.sound.reset();
            car.sound_owner = owner;
            car.sound_traffic = unit.remote && unit.remote_traffic;
            // Other trains, and his own while he is not in it, are heard by
            // the external camera: the groups it activates.
            const bool outside = u != 0 || unit_owner != formats::SoundOwner::player_train;
            if (const auto* group = car.script->select_group(owner, outside)) {
                auto lookup = [this, path = car.script_path](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
                    const auto file = audio::find_sound_file(*vfs_, path, name);
                    return file ? bank_->get(*file) : nullptr;
                };
                car.sound = std::make_unique<audio::SoundInstance>(car.script, *group, owner, std::move(lookup), seed * 7919u + 17u);
                car.sound->preload();
                if (!car.remote_sound_restore.empty()) car.sound->restore(std::exchange(car.remote_sound_restore, {}));
                // OPENRTS_SOUND_TRACE: the player's train's cars too, and
                // another player's train's (the network game).
                if (sound_trace() && (u == 0 || unit.remote))
                    car.sound->set_trace((u == 0 ? std::string() : "train " + std::to_string(u + 1) + " ") + "car " + std::to_string(i + 1) + " " +
                                         car.definition->name + " (" + car.script_path.str() + ")");
            }
        }
        if (car.sound) car.sound->set_random_loop_phase(random_loop_phase_, (static_cast<std::uint64_t>(u + 1) << 32) | (i + 1));
    }
    }
    for (std::size_t u = 0; u < units_.size(); ++u) {
    auto& unit = units_[u];
    const auto& states = unit.train->cars();
    for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i) {
        auto& car = unit.cars[i];
        const auto& state = states[i];
        const auto here = pose(unit, i);
        const auto position = (here.front + here.rear) * 0.5f;
        // Other trains are heard by their outside groups (RTS 0x44AB7C).
        audio::SoundInputs inputs{.camera = u == 0 ? sound_camera() : audio::SoundCamera::external, .position = position};
        // In the train (its cab or a car): its sounds ride with him.
        inputs.with_listener = u == 0 && viewing_inside();
        // The Doppler shift by the car's velocity from the simulation.
        inputs.velocity = car_velocity(unit, i);
        // Every car's sound as heard from the engineer's room (0x44AB7C).
        inputs.gain = outside_gain_;
        // RTS 0x44AB7C: the speed without its sign (fabs of the wagon's), the
        // acceleration along the way it moves (speeding up positive). Signed,
        // a turned section or running back gave a speed below 0: the 3СЛ2М's
        // Speed_Inc_Past 1.38 loop never started there (testers 2026-11-15).
        inputs[formats::SoundVariable::speed] = std::abs(state.velocity);
        inputs[formats::SoundVariable::distance] = glm::distance(camera.eye(), position);
        inputs[formats::SoundVariable::distance_travelled] = static_cast<float>(std::abs(state.travelled));
        inputs[formats::SoundVariable::acceleration] = state.velocity >= 0.0f ? state.acceleration : -state.acceleration;
        // RTS (0x4F6DA9): the curve's radius without its sign, the straight
        // (0) as 10 000 000 m. The VL80's curve squeal starts below 680 m and
        // stops above it, its volume 0 beyond 870 m: with 0 on the straight
        // it went on at full volume after the curve, standing too.
        inputs[formats::SoundVariable::radius] = state.radius == 0.0f ? 1.0e7f : std::abs(state.radius);
        // The car's sounds' variables (take_sound_variables): its DLL's
        // (SMSObject Var1..Var8), or another client's train's as its owner
        // sends them (set_remote_sound; a player's train made the server's
        // TRAFFIC goes by its throttle, not its owner's last).
        if (const auto& vars = sounds_of(car).vars; vars && !unit.remote_traffic) {
            for (int k = 0; k < 8; ++k)
                inputs.variables[static_cast<std::size_t>(formats::SoundVariable::variable1) + static_cast<std::size_t>(k)] =
                    (*vars)[static_cast<std::size_t>(k)];
        } else if (car.definition->engine && (unit.traffic || unit.remote_traffic)) {
            // A traffic engine (RTS 0x424488): the seeming throttle from its
            // acceleration, as a pull while it accelerates; the server's
            // TRAFFIC train's worked out here (set_remote_traffic).
            const float throttle = unit.traffic ? unit.traffic->throttle() : unit.remote_throttle;
            const bool pulling = unit.traffic ? unit.traffic->acceleration() > 0.0f : unit.remote_pulling;
            inputs[formats::SoundVariable::variable1] = throttle;
            inputs[formats::SoundVariable::variable2] = pulling ? throttle : 0.0f;
            inputs[formats::SoundVariable::variable3] = 0.0f;
        } else if (car.definition->engine && driver_ && u == 0) {
            // MSTS meaning of the engine variables (a DLL sets them in RTS).
            inputs[formats::SoundVariable::variable1] =
                static_cast<float>(driver_->throttle) / static_cast<float>((std::max)(driver_->notches, 1u));
            const float limit = (std::max)(car.definition->mass * 10.0f * (std::max)(car.definition->adhesion[1], 0.1f), 1.0f);
            inputs[formats::SoundVariable::variable2] = std::abs(state.force) / limit;
            inputs[formats::SoundVariable::variable3] = state.cylinder / 5.0f;
        }
        const bool shared = !unit.remote && shared_sound_.contains(unit.train->id());
        if (shared) {
            for (int k = 0; k < 8; ++k)
                car.net_vars[static_cast<std::size_t>(k)] =
                    inputs.variables[static_cast<std::size_t>(formats::SoundVariable::variable1) + static_cast<std::size_t>(k)];
            car.net_travelled = inputs[formats::SoundVariable::distance_travelled];
        }
        if (car.sound) {
            inputs.events = sounds_of(car).events;
            inputs.discrete = sounds_of(car).triggers;
            car.sound->set_category(sound_category(unit, u));
            car.sound->update(elapsed, inputs, sound);
            inputs.events = {};
            inputs.discrete = {};
        }
        if (shared) {
            // The codes the exterior sound took through its trigger pairs
            // (SoundInstance::passed): a pair's On code a DLL posts every step
            // goes once, as rts1.exe sends them. Without a sound object (sound
            // off) the codes as posted.
            const auto* group = car.sound ? &car.sound->group() : nullptr;
            for (const auto code : car.sound ? car.sound->passed() : sounds_of(car).triggers) {
                // NonDistributableTriggers: not sent over the network (RTS).
                if (group && std::find(group->non_distributable.begin(), group->non_distributable.end(), code) !=
                                 group->non_distributable.end())
                    continue;
                if (car.net_triggers.size() < 96) car.net_triggers.push_back(code); // RTS's queue holds 96
            }
        }
        // The cab's (salon's) script hears the car's rail events too: the
        // ЭД4М / ЭД9М cab and motor-car salon scripts have their switch
        // knock there (Event_Trigger WagonOnJunction), silent before.
        const auto car_events = std::move(sounds_of(car).events);
        inputs.events = car_events;
        sounds_of(car).events.clear();
        sounds_of(car).triggers.clear();
        update_cab_sound(unit, u, i, inputs, elapsed, camera, sound);
        inputs.events = {};
        update_aux_sounds(unit, u, i, inputs, elapsed, camera, sound);
        // The scenario's sounds on the car (SendSoundTrigger): heard as its
        // cab's while the player is in it, else from the car.
        for (auto& extra : car.activity_sounds) {
            if (!extra.tried) {
                extra.tried = true;
                auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*vfs_, extra.path));
                if (script->ok()) {
                    extra.script = script;
                    if (const auto* group = script->select_group(formats::SoundOwner::player_train)) {
                        auto lookup = [this, path = extra.path](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
                            const auto file = audio::find_sound_file(*vfs_, path, name);
                            return file ? bank_->get(*file) : nullptr;
                        };
                        extra.instance = std::make_unique<audio::SoundInstance>(script, *group, formats::SoundOwner::player_train,
                                                                                std::move(lookup), 7919u + static_cast<std::uint32_t>(extra.object));
                        extra.instance->preload();
                    }
                } else {
                    std::cout << trf("activity sound %s: %s", extra.path.str().c_str(), script->error.c_str()) << '\n';
                }
            }
            if (!extra.instance) {
                extra.pending.clear();
                continue;
            }
            audio::SoundInputs heard = inputs;
            const bool in_it = aboard(unit, u) && viewing_inside() && i == cab_car_;
            if (in_it) {
                heard.at_listener = true;
                heard.gain = 1.0f;
            }
            heard.discrete = extra.pending;
            heard.events = {};
            extra.instance->set_category(sound_category(unit, u));
            extra.instance->update(elapsed, heard, sound);
            extra.pending.clear();
        }
    }
    }
    update_extra_sounds(elapsed, camera, sound);
    play_arcs(sound);
}

// A script with a stop sound of its own (a squeal or a skrip, not a
// flange's or a switch's): openRTS's squeal then stays silent for the car.
bool TrainView::script_squeals(const formats::SoundScript* script) {
    if (!script) return false;
    if (const auto it = script_squeals_.find(script); it != script_squeals_.end()) return it->second;
    bool found = false;
    for (const auto& group : script->groups)
        for (const auto& stream : group.streams)
            for (const auto& trigger : stream.triggers)
                for (const auto& action : trigger.actions)
                    for (const auto& file : action.files) {
                        auto name = file.name;
                        for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        // The cars' own stop sounds: DHsqueal (freight), rw_ / x_wagon_squeal
                        // (coaches), braking_squeal (ТУ6), the ТЭМ2's skrip; not a flange's
                        // squeal in the curves nor the switches' skrip_strelka.
                        const bool squeal = name.find("squeal") != std::string::npos && name.find("flange") == std::string::npos;
                        const bool skrip = name.find("skrip") != std::string::npos && name.find("strelk") == std::string::npos;
                        if (squeal || skrip) found = true;
                    }
    script_squeals_.emplace(script, found);
    return found;
}

std::optional<renderer::ModelRainGlass> TrainView::rain_glass(const float amount, const float time, const float since) {
    if ((amount <= 0.0f && season_ != 3) || !viewing_inside() || !cab_room_ || units_.empty() || !units_.front().train)
        return std::nullopt;
    const CabView* cab = engineer_cab();
    if (!cab) return std::nullopt;
    renderer::ModelRainGlass r{.amount = amount, .time = time, .since = since, .speed = static_cast<float>(std::abs(units_.front().train->speed()))};
    if (rain_cab_ != cab) {
        rain_cab_ = cab;
        rain_wiped_.fill(-1.0e9f);
        rain_has_grid_ = false;
        rain_prev_.clear();
        cab_frost_ = 0.0f;
        frost_time_ = time;
    }
    // The drops' run: up (back, on the side) on the move, down standing;
    // integrated, so a change of speed carries them on smoothly.
    {
        const float dt = std::clamp(time - rain_flow_time_, 0.0f, 0.1f);
        rain_flow_time_ = time;
        const float moving = std::clamp((r.speed - 3.0f) / 12.0f, 0.0f, 1.0f);
        const float rate = -0.004f + (0.03f + r.speed * 0.002f + 0.004f) * moving;
        rain_flow_ = std::fmod(rain_flow_ + rate * dt, 1000.0f);
        r.flow = rain_flow_;
        // The side windows: blown back (towards -z, the cab's rear) and a
        // little down on the move, sliding down standing.
        const glm::vec2 way{-(0.02f + r.speed * 0.004f) * moving, -0.004f - 0.01f * moving};
        rain_side_ += way * dt;
        rain_side_ = glm::vec2{std::fmod(rain_side_.x, 1000.0f), std::fmod(rain_side_.y, 1000.0f)};
        r.side_x = rain_side_.x;
        r.side_y = rain_side_.y;
        const glm::vec2 dir = glm::normalize(way);
        r.side_dir_x = dir.x;
        r.side_dir_y = dir.y;
        // The snow: pushed only on the move (standing it stays where it
        // stuck), at some third of the water's pace.
        snow_flow_ = std::fmod(snow_flow_ + (0.01f + r.speed * 0.0008f) * moving * dt, 1000.0f);
        snow_side_ += glm::vec2{-(0.008f + r.speed * 0.0015f), -0.002f} * moving * dt;
        snow_side_ = glm::vec2{std::fmod(snow_side_.x, 1000.0f), std::fmod(snow_side_.y, 1000.0f)};
        r.snow_flow = snow_flow_;
        r.snow_side_x = snow_side_.x;
        r.snow_side_y = snow_side_.y;
    }
    // Ice on the windows: only where the cab has a heating switch at all
    // (the request's mandatory check); a winter with the heating off grows
    // it, the switch melts it. Window heating clears the glass at once; the
    // cabin's heater keeps it thinner but does not clear it.
    {
        const auto contains = [](const std::string& text, const std::string_view needle) {
            return text.find(needle) != std::string::npos;
        };
        int window_heat = -1, cabin_heat = -1;
        for (const auto& sw : cab->description().switches) {
            const std::string text = sw.name + " " + sw.hint;
            const bool window = contains(text, "окон") || contains(text, "Окон") || contains(text, "стекл") ||
                                contains(text, "Стекл") || contains(text, "window") || contains(text, "Window") ||
                                contains(text, "defrost") || contains(text, "Defrost") || contains(text, "обдув") ||
                                contains(text, "Обдув");
            const bool heat = contains(text, "обогрев") || contains(text, "Обогрев") || contains(text, "калорифер") ||
                              contains(text, "Калорифер") || contains(text, "отопление") || contains(text, "Отопление") ||
                              contains(text, "heat") || contains(text, "Heat");
            if (window && window_heat < 0) window_heat = static_cast<int>(sw.id);
            if (heat && cabin_heat < 0) cabin_heat = static_cast<int>(sw.id);
        }
        float target = 0.0f;
        if (season_ == 3 && (window_heat >= 0 || cabin_heat >= 0)) {
            const auto on = [&](const int id) {
                if (id < 0) return false;
                const auto state = cab_switch_state(static_cast<std::uint32_t>(id));
                return state && state->first > 0;
            };
            const bool window_on = on(window_heat);
            const bool cabin_on = on(cabin_heat);
            target = window_on ? 0.0f : (cabin_on ? 0.45f : 1.0f);
            target *= weather_ == 1 ? 1.0f : weather_ == 2 ? 0.45f : 0.7f;
        }
        const float dt = std::clamp(time - static_cast<float>(frost_time_), 0.0f, 0.5f);
        frost_time_ = time;
        cab_frost_ += (target - cab_frost_) * std::clamp(dt * 0.25f, 0.0f, 1.0f);
        if (season_ != 3) cab_frost_ = 0.0f;
        r.frost = cab_frost_;
    }
    std::vector<glm::vec3> points;
    cab->wiper_points(points);
    const auto& room = *cab_room_;
    r.x0 = room.lower.x;
    r.x1 = room.upper.x;
    r.y0 = room.lower.y;
    r.y1 = room.upper.y;
    // The wipers' glass: the room's wall their blades are nearer (kept
    // while they rest: what they wiped stays wiped, the drops coming back).
    if (!points.empty()) {
        const glm::vec3 centre = (room.lower + room.upper) * 0.5f;
        float z = 0.0f;
        for (const auto& p : points) z += p.z;
        rain_front_ = z / static_cast<float>(points.size()) >= centre.z ? 1.0f : -1.0f;
        rain_has_grid_ = true;
    }
    r.front = rain_front_;
    r.wiped_glass = rain_has_grid_;
    r.wiped = rain_wiped_;
    if (points.empty()) {
        rain_prev_.clear();
        return r;
    }
    constexpr int columns = renderer::rain_grid_columns, rows = renderer::rain_grid_rows;
    const float w = (std::max)(r.x1 - r.x0, 0.01f), h = (std::max)(r.y1 - r.y0, 0.01f);
    const auto cell = [&](const glm::vec3& p) {
        return glm::vec2{(p.x - r.x0) / w * columns, (p.y - r.y0) / h * rows};
    };
    // Every cell a triangle (in cells) covers or comes within 0.75 of.
    const auto fill = [&](const glm::vec2 a, const glm::vec2 b, const glm::vec2 c) {
        const glm::vec2 lo = glm::min(a, glm::min(b, c)) - 1.0f, hi = glm::max(a, glm::max(b, c)) + 1.0f;
        const int x0 = (std::max)(0, static_cast<int>(std::floor(lo.x))), x1 = (std::min)(columns - 1, static_cast<int>(std::floor(hi.x)));
        const int y0 = (std::max)(0, static_cast<int>(std::floor(lo.y))), y1 = (std::min)(rows - 1, static_cast<int>(std::floor(hi.y)));
        const auto cross = [](const glm::vec2 u, const glm::vec2 v) { return u.x * v.y - u.y * v.x; };
        const auto near_edge = [](const glm::vec2 p, const glm::vec2 u, const glm::vec2 v) {
            const glm::vec2 d = v - u;
            const float l = glm::dot(d, d);
            const float t = l > 1e-8f ? std::clamp(glm::dot(p - u, d) / l, 0.0f, 1.0f) : 0.0f;
            return glm::length(p - (u + d * t)) <= 0.75f;
        };
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const glm::vec2 p{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                const float d1 = cross(b - a, p - a), d2 = cross(c - b, p - b), d3 = cross(a - c, p - c);
                const bool inside = (d1 >= 0 && d2 >= 0 && d3 >= 0) || (d1 <= 0 && d2 <= 0 && d3 <= 0);
                if (inside || near_edge(p, a, b) || near_edge(p, b, c) || near_edge(p, c, a))
                    rain_wiped_[static_cast<std::size_t>(y * columns + x)] = time;
            }
    };
    // The blades where they are, and the strip each edge swept since the
    // last frame (a blade moves farther than a cell in one).
    const bool sweep = rain_prev_.size() == points.size();
    for (std::size_t t = 0; t + 2 < points.size(); t += 3) {
        const glm::vec2 v[3] = {cell(points[t]), cell(points[t + 1]), cell(points[t + 2])};
        fill(v[0], v[1], v[2]);
        if (!sweep) continue;
        for (int e = 0; e < 3; ++e) {
            const glm::vec2 a = v[e], b = v[(e + 1) % 3];
            const glm::vec2 pa = cell(rain_prev_[t + e]), pb = cell(rain_prev_[t + (e + 1) % 3]);
            fill(pa, a, b);
            fill(pa, b, pb);
        }
    }
    rain_prev_ = std::move(points);
    r.wiped = rain_wiped_;
    return r;
}

void TrainView::update_extra_sounds(const float elapsed, const ViewerCamera& camera, audio::AudioEngine& sound) {
    if (!extra_sounds_) {
        extra_sounds_ = std::make_unique<TrainExtraSounds>([this](const core::VirtualPath& path) -> std::shared_ptr<const audio::AudioClip> {
            return vfs_ && assets::exists(*vfs_, path) ? bank_->get(path) : nullptr;
        });
    }
    const bool squeal = sound_extras().brake_squeal;
    std::vector<ExtraSoundTrain> trains;
    if (squeal) {
        const glm::vec3 eye = camera.eye();
        for (std::size_t u = 0; u < units_.size(); ++u) {
            auto& unit = units_[u];
            if (!unit.train) continue;
            const auto& states = unit.train->cars();
            if (states.empty() || unit.current.empty()) continue;
            // Only trains within earshot.
            if (glm::distance(pose(unit, 0).front, eye) > 600.0f && glm::distance(pose(unit, states.size() - 1).rear, eye) > 600.0f) continue;
            ExtraSoundTrain t;
            t.id = unit.train->id();
            t.speed = std::abs(states.front().velocity);
            t.deceleration = states.front().velocity >= 0.0f ? -states.front().acceleration : states.front().acceleration;
            t.inside = u == 0 && viewing_inside();
            t.category = sound_category(unit, u);
            for (std::size_t i = 0; i < unit.cars.size() && i < states.size() && i < unit.current.size(); ++i) {
                const auto here = pose(unit, i);
                t.cars.push_back({.position = (here.front + here.rear) * 0.5f,
                                  .velocity = car_velocity(unit, i),
                                  .speed = std::abs(states[i].velocity),
                                  .cylinder = states[i].cylinder,
                                  .squeals = !script_squeals(unit.cars[i].script.get())});
            }
            trains.push_back(std::move(t));
        }
    }
    extra_sounds_->update(elapsed, trains, camera.eye(), outside_gain_, squeal, sound);
}

void TrainView::update_savpe(const float elapsed, audio::AudioEngine* sound) {
    const auto off = [&] {
        if (!savpe_) return;
        if (sound) savpe_->stop(*sound);
        savpe_.reset();
    };
    update_savpe_panel(elapsed);
    // Its keys' beep: the last press cuts the one before (the script's HaltPlayback).
    if (sound) {
        if (savpe_beep_voice_ && !sound->playing(savpe_beep_voice_)) {
            sound->release(savpe_beep_voice_);
            savpe_beep_voice_ = 0;
        }
        if (savpe_beeps_ > 0) {
            if (savpe_beep_voice_) sound->stop(savpe_beep_voice_);
            savpe_beep_voice_ = 0;
            if (!bank_ && vfs_) bank_ = std::make_unique<audio::SoundBank>(vfs_);
            std::shared_ptr<const audio::AudioClip> clip;
            if (savpe_beep_path_ && bank_) clip = bank_->get(*savpe_beep_path_);
            if (!clip) {
                if (!savpe_beep_made_) savpe_beep_made_ = make_savpe_beep();
                clip = savpe_beep_made_;
            }
            savpe_beep_voice_ = sound->play(std::move(clip), audio::VoicePlayback::once, audio::VoiceSpace::flat);
            // Its volume given: a voice starts silent until set (2026-12-20:
            // the beep, as the announcements, was played at 0). Full, as the
            // script's stream of volume 2.
            if (savpe_beep_voice_) {
                sound->set_category(savpe_beep_voice_, audio::SoundCategory::own_train);
                sound->set(savpe_beep_voice_, 1.0f, 1.0f, glm::vec3(0.0f));
                // OPENRTS_SOUND_TRACE (automated runs): the beep as the mixer took it.
                if (sound_trace())
                    std::fprintf(stderr, "[savpe-sound] key beep (%s): voice %llu, its volume in the mixer %.3f\n",
                                 savpe_beep_path_ ? savpe_beep_path_->str().c_str() : "made", static_cast<unsigned long long>(savpe_beep_voice_),
                                 sound->voice_volume(savpe_beep_voice_));
            }
        }
    }
    savpe_beeps_ = 0;
    const bool go = std::exchange(savpe_go_, false);
    const bool chosen = std::exchange(savpe_chosen_, false);
    if (own_savpe_ != 1 || units_.empty() || units_.front().role != Role::driven || !network_ || !vfs_ || !dispatcher_ ||
        (legacy_ && !legacy_->savpe_stubbed() && !legacy_->savpe_beside()))
        return off();
    auto& unit = units_.front();
    // The car with the САВПЭ (its Usavp.dll naming the САВПЭ's «Сеть» or
    // screen, LegacyConsist::is_savpe_library) and its script: its voice is
    // the device's. With the DLLs, the cab the player drives, as its screen
    // and keys (update_savpe_panel); without them, the first such car. None:
    // nothing said (testers 2026-12-24: a cab without a САВПЭ, whose
    // Usavp.dll runs other devices alone, gave the welcome at the start).
    const auto script_of = [](const auto& car) {
        std::optional<core::VirtualPath> out;
        if (!car.definition || !car.definition->engine) return out;
        for (const auto& library : car.definition->engine->aux_libraries) {
            if (library.sound.empty() || !trainplugin::LegacyConsist::is_savpe_library(library)) continue;
            if (const auto folder = core::VirtualPath::parse("TRAINS/TRAINSET/" + car.folder))
                if (const auto path = folder->resolve(library.sound)) out = *path;
            break;
        }
        return out;
    };
    std::optional<core::VirtualPath> script;
    if (legacy_) {
        if (const auto player = legacy_->player(); player < unit.cars.size()) script = script_of(unit.cars[player]);
    } else {
        for (std::size_t i = 0; i < unit.cars.size() && !script; ++i) script = script_of(unit.cars[i]);
    }
    const auto id = unit.train->id();
    const auto* route = dispatcher_->route(id);
    // Put on a path, the train has it as its route for the САВПЭ alone.
    if (!route && id == placed_train_ && !placed_path_.empty()) {
        if (!placed_route_) {
            placed_route_ = std::make_unique<simulation::TrainRoute>();
            if (const auto* path = find_path(placed_path_)) {
                std::string error;
                if (auto plan = simulation::plan_from_path(*network_, *path, &error)) *placed_route_ = simulation::build_route(*network_, *plan);
            }
        }
        if (placed_route_->ok()) route = placed_route_.get();
    }
    // A saved timetable taken by its number, the train with no path of its
    // own (a network game: the server sends none; testers 2026-12-22): the
    // path it was made on, the train found on it by its place.
    if (!route && savpe_timetable_ && !savpe_timetable_->path.empty()) {
        if (!savpe_timetable_route_ || savpe_timetable_route_path_ != savpe_timetable_->path) {
            savpe_timetable_route_path_ = savpe_timetable_->path;
            savpe_timetable_route_ = std::make_unique<simulation::TrainRoute>();
            std::string error;
            if (const auto* path = find_path(savpe_timetable_route_path_)) {
                if (auto plan = simulation::plan_from_path(*network_, *path, &error)) *savpe_timetable_route_ = simulation::build_route(*network_, *plan);
            }
            if (!savpe_timetable_route_->ok())
                std::cout << trf("САВПЭ: the path %s of train %u's timetable is not found on this route: its stops not announced",
                                 savpe_timetable_route_path_.c_str(), savpe_timetable_->number)
                          << '\n';
        }
        if (savpe_timetable_route_->ok()) route = savpe_timetable_route_.get();
    }
    if (script && !route && savpe_no_route_told_ != id) {
        // Said once a train: the usual "it says nothing" off a path.
        savpe_no_route_told_ = id;
        std::cout << tr("САВПЭ: the train has no path (an activity, a timetable or a path it was put on): no stops to announce") << '\n';
    }
    if (!script || !route) return off();
    const SavpeVoice::Setup setup{.train = id,
                                  .route = route,
                                  .script = *script,
                                  .route_folder = std::string(route_.filename()),
                                  .timetable = savpe_timetable_ ? &*savpe_timetable_ : nullptr,
                                  .timetable_version = savpe_timetable_version_,
                                  // The number on its keys: the train's own recordings where they fit.
                                  .number = savpe_panel_ ? savpe_panel_->train() : 0u};
    // Driven by ПУСК when the cab has the key (USAVP_STB, USAVP_START).
    const bool keyed = savpe_panel_ && (savpe_controls_.go >= 0 || savpe_controls_.go_desk >= 0);
    if (!savpe_ || !savpe_->fits(setup)) {
        off();
        savpe_ = std::make_unique<SavpeVoice>();
        ++savpe_made_;
        savpe_reckoning_.reset();
        savpe_->set_keyed(keyed);
        std::string log;
        savpe_->make(setup, *network_, *vfs_, log);
        if (!log.empty()) std::cout << log << '\n';
        // A timetable made before: its stops by the path's names now (the
        // version kept: only the names shown change).
        if (savpe_timetable_ && simulation::savpe_take_names(*savpe_timetable_, savpe_->all_stops()))
            std::cout << trf("САВПЭ: the timetable of train %u shows its stops by the path's names now", savpe_timetable_->number) << '\n';
        // The screen counts the way to the device's stops, by the timetable's times.
        if (savpe_panel_) {
            savpe_panel_->set_stops(savpe_->device().along(), savpe_->lengths(), savpe_->arrival(), savpe_->departure());
            if (savpe_->line() >= 0) savpe_panel_->set_route(savpe_->line());
        }
        // The start menu's «make a САВПЭ timetable when the train appears»: once a train.
        if (!network_game_ && savpe_maker_train_ != id && remembered("savpe_maker_on_spawn").value_or("0") == "1") {
            savpe_maker_train_ = id;
            open_savpe_maker();
        }
    }
    // The train chosen on the keys or by a timetable made: driven by ПУСК,
    // the welcome now (testers 2026-12-21: the old one says it then).
    if (chosen) savpe_->chosen();
    std::optional<double> along;
    if (route == placed_route_.get() || route == savpe_timetable_route_.get()) along = savpe_->locate(*unit.train);
    else if (const auto* progress = dispatcher_->progress(id); progress && progress->on_route) along = savpe_->along(progress->leg, progress->head);
    // Off its path's own track (another track of a station, a junction set
    // otherwise): counted on from its last place on the path, as the real
    // one by its wheel; a place of the route beside its leading end (up to
    // 200 m, looked for twice a second) taken when it agrees with that count
    // (testers 2026-12-18 and 2026-12-22: the old САВПЭ went by its pickets;
    // a platform 100–150 m from the timetable's track). Not on its path yet:
    // a place within 20 m.
    const double moved = unit.train->speed() * elapsed;
    if (along) {
        savpe_reckoning_.on_path(*along, moved);
        savpe_beside_wait_ = 0.0f;
    } else {
        std::vector<simulation::SavpeBeside> beside;
        savpe_beside_wait_ -= elapsed;
        if (savpe_beside_wait_ <= 0.0f) {
            savpe_beside_wait_ = 0.5f;
            for (const auto& [end, front] : {std::pair{unit.train->front_end(), true}, std::pair{unit.train->rear_end(), false}}) {
                if (!end) continue;
                for (const auto& c : simulation::route_crossings(*network_, *route, end->pose(), simulation::SavpeReckoning::beside_reach))
                    beside.push_back({.along = savpe_->along(c.leg, c.distance), .off = c.off, .front = front});
            }
        }
        along = savpe_reckoning_.off_path(moved, beside);
    }
    // The coordinate of its leading end (the КЛУБ's, from the DLLs' feed).
    float km = -1.0f;
    if (legacy_ && legacy_->driver()) {
        const auto& milepost = legacy_->driver()->route_feed().milepost();
        if (milepost.known) {
            const auto* progress = dispatcher_->progress(id);
            const bool front = !progress || progress->front_leads;
            km = simulation::car_milepost(milepost, front ? unit.train->length() : 0.0);
        }
    }
    // Without the DLLs' coordinate (a train without them, or they have none
    // yet): its own by the pickets, worked out as theirs (testers
    // 2026-12-18: the old САВПЭ went by the pickets).
    if (km < 0.0f) {
        if (savpe_milepost_train_ != id) {
            savpe_milepost_train_ = id;
            savpe_milepost_ = {};
        }
        if (const auto rear = unit.train->rear_end(); rear && (!savpe_milepost_.known || std::abs(unit.train->speed()) > 0.0))
            simulation::update_milepost(savpe_milepost_, *network_, rear->node(), rear->offset(), rear->forward(), unit.train->speed() * elapsed);
        const auto* progress = dispatcher_->progress(id);
        const bool front = !progress || progress->front_leads;
        km = simulation::car_milepost(savpe_milepost_, front ? unit.train->length() : 0.0);
    }
    // Its place not known (away from its path, no coordinate from the КЛУБ):
    // nothing announced, no way or target speed on the screen; told once
    // till found (testers 2026-12-18: an ЭД2Т with a made timetable showed
    // neither and said nothing).
    if (const bool lost = !along && km < 0.0f; lost != savpe_place_lost_) {
        savpe_place_lost_ = lost;
        std::cout << (lost ? tr("САВПЭ: the train is not found on its path and has no coordinate: nothing announced, no way to a stop")
                           : tr("САВПЭ: the train is on its path again"))
                  << '\n';
    }
    if (sound && !bank_) bank_ = std::make_unique<audio::SoundBank>(vfs_);
    // Its «Сеть» (the cab's switch): without it nothing said; ПУСК the screen took.
    savpe_->set_keyed(keyed);
    savpe_->set_power(!savpe_panel_ || savpe_panel_->powered());
    // The screen's clock (the time set on its keys): the announcement when
    // the screen's countdown shows under 15 s.
    savpe_->set_clock(savpe_panel_ ? savpe_panel_->clock(day_time_) : day_time_);
    // ТЕСТ's pause, in a cab with the key (no key: never paused).
    savpe_->set_paused(savpe_panel_ && savpe_controls_.test >= 0 && savpe_panel_->paused());
    if (go) savpe_->go(*vfs_);
    savpe_->set_speaker(static_cast<audio::SpeakerWear>(std::clamp(sound_extras().savpe_speaker, 0, 2)));
    savpe_->update(along, km, static_cast<float>(unit.train->speed()), elapsed, sound, bank_.get(), *vfs_);
    // The timetable window follows the train, open or not (when it came, when it left).
    savpe_window_.follow(savpe_window_now(), elapsed);
}

const std::vector<std::string>* TrainView::savpe_station_names(const bool wait) {
    if (savpe_station_names_) return &*savpe_station_names_;
    // The route's database, loaded for the signals (waited for on a click
    // in a window, once).
    const auto* units = signal_units();
    if (!units && wait && signal_units_.valid()) {
        signal_units_.wait();
        units = signal_units();
    }
    if (!units) return nullptr;
    std::vector<std::string> names;
    for (const auto& point : units->database.points)
        if (!point.station.empty()) names.push_back(point.station);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    std::cout << trf("САВПЭ: %zu stations in the route's station base: the other platforms are halts (о.п.)", names.size()) << '\n';
    savpe_station_names_ = std::move(names);
    return &*savpe_station_names_;
}

void TrainView::toggle_savpe_timetable() {
    savpe_window_.toggle();
    remember("savpe_timetable_window", savpe_window_.is_open() ? "1" : "0");
}

SavpeTimetableWindow::Now TrainView::savpe_window_now() {
    SavpeTimetableWindow::Now now;
    now.has_device = savpe_ != nullptr;
    now.clock = day_time_;
    if (!units_.empty() && units_.front().train) now.speed = static_cast<float>(units_.front().train->speed());
    if (savpe_timetable_) {
        now.number = savpe_timetable_->number;
        now.path = savpe_timetable_->path;
    }
    if (savpe_panel_) {
        now.keyed = savpe_controls_.go >= 0 || savpe_controls_.go_desk >= 0;
        now.powered = savpe_panel_->powered();
    }
    if (!savpe_) return now;
    now.voices = savpe_->train_voices();
    now.started = savpe_->device().started();
    now.place = savpe_->place();
    now.version = savpe_made_;
    const auto& stops = savpe_->device().stops();
    const auto& along = savpe_->device().along();
    // The stops' kinds by the station base, once a list (in the window only, not each frame).
    const auto* stations = savpe_window_station_made_ != savpe_made_ && savpe_window_.is_open() ? savpe_station_names(false) : nullptr;
    if (stations) {
        auto marked = stops;
        simulation::savpe_mark_halts(marked, *stations);
        savpe_window_station_.assign(marked.size(), 0);
        for (std::size_t i = 0; i < marked.size(); ++i) savpe_window_station_[i] = marked[i].station ? 1 : 0;
        savpe_window_station_made_ = savpe_made_;
    }
    const auto lengths = savpe_->lengths();
    const auto& arrival = savpe_->arrival();
    const auto& departure = savpe_->departure();
    for (std::size_t i = 0; i < stops.size() && i < along.size(); ++i)
        now.stops.push_back({.name = stops[i].name,
                             .station = i < savpe_window_station_.size() && savpe_window_station_made_ == savpe_made_ ? savpe_window_station_[i] != 0
                                                                                                                      : stops[i].station,
                             .along = along[i],
                             .length = i < lengths.size() ? lengths[i] : stops[i].length,
                             .arrival = i < arrival.size() ? arrival[i] : -1.0,
                             .departure = i < departure.size() ? departure[i] : -1.0});
    return now;
}

void TrainView::draw_savpe_window() {
    // Open as it was left (the viewer's state), read once.
    if (!savpe_window_remembered_) {
        savpe_window_remembered_ = true;
        savpe_window_.set_open(remembered("savpe_timetable_window").value_or("0") == "1");
    }
    if (!savpe_window_.is_open()) return;
    if (savpe_window_.draw(savpe_window_now())) remember("savpe_timetable_window", "0");
}

void TrainView::update_savpe_panel(const float elapsed) {
    const auto none = [&] {
        savpe_panel_.reset();
        savpe_car_ = SIZE_MAX;
        savpe_keys_.clear();
        savpe_beep_path_.reset();
    };
    if (own_savpe_ != 1 || units_.empty() || units_.front().role != Role::driven || !legacy_ ||
        !(legacy_->savpe_stubbed() || legacy_->savpe_beside()))
        return none();
    auto& unit = units_.front();
    const auto car = legacy_->player();
    if (car >= unit.cars.size()) return none();
    if (car != savpe_car_ || !savpe_panel_) {
        none();
        // The cab car's САВПЭ: its switches, lamp and screen by its .eng.
        savpe_controls_ = {};
        const auto* definition = unit.cars[car].definition;
        if (definition && definition->engine)
            for (const auto& library : definition->engine->aux_libraries)
                if (trainplugin::LegacyConsist::is_savpe_module(library.module)) {
                    savpe_controls_ = simulation::savpe_controls(library.parameters);
                    // Its key beep beside its sound script, as the script plays it.
                    savpe_beep_codes_.clear();
                    if (!library.sound.empty())
                        if (const auto folder = core::VirtualPath::parse("TRAINS/TRAINSET/" + unit.cars[car].folder))
                            if (const auto script = folder->resolve(library.sound)) {
                                if (const auto pick = script->parent().resolve("SAVPE_PICK.wav"))
                                    if (vfs_ && assets::exists(*vfs_, *pick)) savpe_beep_path_ = *pick;
                                if (vfs_ && assets::exists(*vfs_, *script))
                                    savpe_beep_codes_ = simulation::savpe_key_beep_codes(formats::load_sound_script(*vfs_, *script));
                            }
                    break;
                }
        if (!savpe_controls_.any()) return;
        savpe_car_ = car;
        savpe_panel_.emplace(savpe_controls_.train);
        // Its date page: today's, and its base's (the route's timetables saved last).
        const auto date = [](const std::time_t t) {
            std::tm local{};
            localtime_s(&local, &t);
            char text[16];
            std::snprintf(text, sizeof text, "%02d.%02d.%02d", local.tm_mday, local.tm_mon + 1, local.tm_year % 100);
            return std::string(text);
        };
        const auto today = date(std::time(nullptr));
        std::string base = today;
        std::error_code fs_error;
        const auto file = savpe_timetables_file();
        if (std::filesystem::exists(file, fs_error)) {
            const auto written = std::filesystem::last_write_time(file, fs_error);
            if (!fs_error)
                base = date(core::file_time_to_time_t(written));
        }
        savpe_panel_->set_dates(today, base);
        if (savpe_) {
            savpe_panel_->set_stops(savpe_->device().along(), savpe_->lengths(), savpe_->arrival(), savpe_->departure());
            if (savpe_->line() >= 0) savpe_panel_->set_route(savpe_->line());
        }
        if (savpe_timetable_) savpe_panel_->set_train(savpe_timetable_->number);
    }
    const auto* out = legacy_->output(car);
    if (!out) return;
    // A switch as the cab set it (SetState: its State follows once its
    // animation has run, after a quick press is over on most of these keys).
    const auto held = [&](const int id) {
        return id >= 0 && static_cast<std::size_t>(id) < out->switches.size() && out->switches[static_cast<std::size_t>(id)].set_state != 0;
    };
    auto& panel = *savpe_panel_;
    const auto& c = savpe_controls_;
    panel.set_keyed(c.go >= 0 || c.go_desk >= 0);
    panel.set_power(c.power < 0 || held(c.power));
    // Its keys: a press each time one goes down.
    struct Key {
        int id;
        simulation::SavpeKey key;
        int digit;
    };
    std::vector<Key> keys = {{c.go, simulation::SavpeKey::go, 0},       {c.go_desk, simulation::SavpeKey::go, 0},
                             {c.f1, simulation::SavpeKey::f1, 0},
                             {c.f2, simulation::SavpeKey::f2, 0},       {c.limit, simulation::SavpeKey::limit, 0},
                             {c.extra, simulation::SavpeKey::extra, 0}, {c.mode, simulation::SavpeKey::mode, 0},
                             {c.test, simulation::SavpeKey::test, 0},   {c.pause, simulation::SavpeKey::pause, 0},
                             {c.minus, simulation::SavpeKey::minus, 0}};
    for (int d = 0; d < 10; ++d) keys.push_back({c.digits[static_cast<std::size_t>(d)], simulation::SavpeKey::digit, d});
    savpe_keys_.resize(keys.size(), 0);
    bool go_pressed = false, first_go = false;
    for (std::size_t k = 0; k < keys.size(); ++k) {
        const bool now = held(keys[k].id);
        if (now && !savpe_keys_[k]) {
            // Every key beeps while it has power (testers 2026-12-20: on an
            // ЭД9М only ПУСК, ТЕСТ, Ф1, Ф2 and ДОП did).
            if (panel.powered()) ++savpe_beeps_;
            const bool started = panel.started();
            const bool was_paused = panel.paused();
            if (panel.press(keys[k].key, keys[k].digit)) {
                savpe_go_ = true;
                first_go = first_go || !started;
            }
            // ТЕСТ's pause in the log (testers 2026-12-21: "следующая" waits for it).
            if (keys[k].key == simulation::SavpeKey::test && panel.paused() != was_paused)
                std::cout << tr(panel.paused() ? "САВПЭ: ТЕСТ: the pause on, the next stop waits"
                                               : "САВПЭ: ТЕСТ: the pause off, the next stop 15 s before the departure")
                          << '\n';
            if (keys[k].key == simulation::SavpeKey::go) go_pressed = true;
        }
        savpe_keys_[k] = now ? 1 : 0;
    }
    simulation::SavpePanelInputs in;
    in.clock = day_time_;
    in.speed = static_cast<float>(unit.train->speed());
    if (const auto limit = limit_of(unit); limit.current > 0.0f) in.limit = simulation::without_tolerance(limit.current);
    in.aspect = out->cab_aspect;
    if (signals_)
        if (const auto next = signals_->ahead(*unit.train); next.valid) in.signal_distance = static_cast<float>(next.distance);
    if (savpe_) in.place = savpe_->place();
    panel.update(elapsed, in);
    // ПУСК in the log: the way it counts, or why none (testers 2026-12-18:
    // an ЭД2Т with a made timetable showed no way after ПУСК).
    if (go_pressed && !first_go) {
        using Page = simulation::SavpePanel::Page;
        if (!panel.powered()) std::cout << tr("САВПЭ: ПУСК without its «Сеть» does nothing") << '\n';
        else if (panel.page() != Page::run) std::cout << tr("САВПЭ: ПУСК off the run screen does nothing") << '\n';
        else if (!panel.train()) std::cout << tr("САВПЭ: ПУСК: no train's number entered, no way counted") << '\n';
        else if (!in.place) std::cout << tr("САВПЭ: ПУСК: the train's place is not known, no way counted") << '\n';
        else if (!panel.counting()) std::cout << tr("САВПЭ: ПУСК: no stop ahead, no way counted") << '\n';
        else
            std::cout << trf("САВПЭ: ПУСК: the way to the next stop counted, %s hundred metres (%zu stops, the train at %.0f m)",
                             net::to_utf8(panel.texts()[4]).c_str(), savpe_ ? savpe_->device().along().size() : std::size_t{0}, *in.place)
                      << '\n';
    }
    if (const auto number = panel.take_entered_train()) take_savpe_train(*number);
}

std::filesystem::path TrainView::savpe_timetables_file() const {
    // UTF-8 as it is (a route's folder may be named in Cyrillic).
    return user_data_directory() / "savpe" / utf8_path(std::string(route_.filename()) + ".txt");
}

void TrainView::take_savpe_train(const std::uint32_t number) {
    savpe_chosen_ = true;
    // Made in single player (docs/savpe.md, stage 4), taken in a network
    // game too (testers 2026-12-22): the saved ones of this route.
    const auto all = load_savpe_timetables(savpe_timetables_file());
    const auto found = std::find_if(all.begin(), all.end(), [&](const auto& t) { return t.number == number; });
    if (found == all.end()) {
        if (savpe_timetable_) {
            savpe_timetable_.reset();
            ++savpe_timetable_version_;
        }
        std::cout << trf("САВПЭ: no timetable of train %u on this route: the path's stops, no times", number) << '\n';
        return;
    }
    savpe_timetable_ = *found;
    ++savpe_timetable_version_;
    std::cout << trf("САВПЭ: train %u, its timetable taken (made on the path %s)", number, found->path.c_str()) << '\n';
}

void TrainView::open_savpe_maker() {
    if (network_game_) {
        message_ = tr("A САВПЭ timetable is made in single player; here it is taken by the train's number.");
        return;
    }
    if (!savpe_ || units_.empty() || !network_ || !limits_) {
        message_ = tr("A САВПЭ timetable needs openRTS's САВПЭ on the driven train and a path.");
        return;
    }
    auto& unit = units_.front();
    const auto id = unit.train->id();
    const auto* route = dispatcher_ ? dispatcher_->route(id) : nullptr;
    if (!route && placed_route_ && placed_route_->ok()) route = placed_route_.get();
    if (!route) {
        message_ = tr("A САВПЭ timetable needs openRTS's САВПЭ on the driven train and a path.");
        return;
    }
    SavpeMaker::Source source;
    source.path = route == placed_route_.get() && !placed_path_.empty() ? placed_path_ : route->name;
    source.stops = savpe_->all_stops();
    // Stations by the route's station base, the other platforms halts (о.п.).
    const auto* stations = savpe_station_names(true);
    simulation::savpe_mark_halts(source.stops, stations ? *stations : std::vector<std::string>{});
    source.stations_by_base = stations && !stations->empty();
    source.along = savpe_->all_along();
    source.limits = simulation::savpe_route_limits(*network_, *limits_, *route, unit.speed_category());
    source.train_length = unit.train->length();
    for (const auto& car : unit.cars) {
        if (!car.definition || !car.definition->engine || car.definition->engine->max_velocity <= 0.0f) continue;
        const float v = car.definition->engine->max_velocity;
        source.max_speed = source.max_speed > 0.0f ? (std::min)(source.max_speed, v) : v;
    }
    // A loco-hauled train (not a multiple unit, as the brake journal tells
    // it): its traction for a passenger train's times (2026-12-23, testers).
    std::vector<const formats::WagonDefinition*> definitions;
    tape::TrainMakeup makeup;
    for (const auto& car : unit.train->cars()) {
        if (!car.definition) continue;
        definitions.push_back(car.definition);
        ++makeup.cars;
        makeup.length += car.definition->length;
        if (!car.definition->engine) continue;
        const bool seated = car.definition->passenger_capacity > 0.0f;
        makeup.seated_engines += seated ? 1 : 0;
        if (car.definition->engine->max_power >= tape::traction_power_w) {
            ++makeup.traction;
            makeup.seated_traction += seated ? 1 : 0;
        }
    }
    if (!tape::multiple_unit(makeup)) source.hauled = simulation::savpe_hauled(definitions);
    source.clock = day_time_;
    source.line = savpe_->line();
    source.odd_direction = savpe_->odd_direction();
    source.voices = savpe_->voices_text();
    source.file = savpe_timetables_file();
    savpe_maker_.open(std::move(source), savpe_timetable_ ? &*savpe_timetable_ : nullptr);
}

void TrainView::draw_savpe_maker() {
    if (!savpe_maker_.is_open()) return;
    if (auto made = savpe_maker_.draw()) {
        savpe_timetable_ = std::move(*made);
        ++savpe_timetable_version_;
        savpe_chosen_ = true;
        if (savpe_panel_) savpe_panel_->set_train(savpe_timetable_->number);
        std::cout << trf("САВПЭ: train %u made and saved; it goes by it now", savpe_timetable_->number) << '\n';
    }
}

void TrainView::stop_sound(audio::AudioEngine& sound) {
    if (extra_sounds_) extra_sounds_->stop(sound);
    if (savpe_) savpe_->stop(sound);
    savpe_.reset();
    for (const auto& [id, voice] : arc_voices_) sound.stop(voice);
    arc_voices_.clear();
    for (auto& unit : units_) {
        for (auto& car : unit.cars) {
            if (car.sound) car.sound->stop(sound);
            if (car.cab_sound) car.cab_sound->stop(sound);
            for (auto& aux : car.aux_sounds) {
                if (aux.instance) aux.instance->stop(sound);
                if (aux.alerts) aux.alerts->stop(sound);
            }
            for (auto& extra : car.activity_sounds)
                if (extra.instance) extra.instance->stop(sound);
        }
    }
}

// AuxLibrarySound (docs/sound.md): each library of the player's engines has
// an SMS of its own, fed with what that library posts. SingleWagon: only
// while the player is in that car; External: it fades with distance, else
// it is heard as if at the listener; AMBIENT has no position.
// A library script's ЭПК stream alone (the streams taking Brakes.sms's ЭПК
// codes: 56 / 57 the whistle, 106 its block's, 3956 / 3957), for the view
// from a car (F3); none when the script has no such stream.
std::shared_ptr<const formats::SoundScript> TrainView::epk_alert_script(const formats::SoundScript& script) {
    auto alert = std::make_shared<formats::SoundScript>(script);
    bool any = false;
    for (auto& group : alert->groups) {
        std::vector<formats::SoundStream> kept;
        for (const auto& stream : group.streams) {
            const bool epk = std::any_of(stream.triggers.begin(), stream.triggers.end(), [](const formats::SoundTrigger& t) {
                return t.kind == formats::SoundTriggerKind::discrete && (t.code == 56 || t.code == 57 || t.code == 106 || t.code == 3956 || t.code == 3957);
            });
            if (epk) kept.push_back(stream);
        }
        any = any || !kept.empty();
        group.streams = std::move(kept);
    }
    return any ? alert : nullptr;
}

void TrainView::update_aux_sounds(Unit& unit, const std::size_t u, const std::size_t i, const audio::SoundInputs& exterior,
                                  const float elapsed, const ViewerCamera& camera, audio::AudioEngine& sound) {
    auto& car = unit.cars[i];
    // The libraries of every train the DLL host runs: the player's, and the
    // parts cut off from it. RTS makes a library's sound object once, when
    // the library is bound (0x56DC3C), of the kind AuxLibrarySoundType says
    // (WAGON, the default: 5, group 7; 0x4D4B08, 0x4AA540), and updates it
    // every frame whatever its train (0x44AB7C). Only the camera rules see
    // the train: CabCam and PassengerCam need the car in the player's train,
    // ExternalCam a car out of it, SingleWagon the player's own engine.
    const bool player_train = u == 0 && unit.role == Role::driven;
    const bool host = legacy_ && unit.host_train != SIZE_MAX && car.definition->engine;
    // A helper: the engineer's cab he is in, its libraries' triggers and
    // variables from the engineer's stream (helper_output).
    const auto streamed = helping_ && u == 0 && car.definition->engine ? helper_outputs_.find(i) : helper_outputs_.end();
    const bool helped = streamed != helper_outputs_.end();
    if (!host && !helped) {
        for (auto& aux : car.aux_sounds) {
            if (aux.instance) aux.instance->stop(sound);
            if (aux.alerts) aux.alerts->stop(sound);
            aux.instance.reset();
        }
        sounds_of(car).aux_triggers.clear();
        return;
    }
    const auto& libraries = car.definition->engine->aux_libraries;
    if (!car.aux_sounds_tried) {
        car.aux_sounds_tried = true;
        for (std::size_t k = 0; k < libraries.size(); ++k) {
            const auto& library = libraries[k];
            if (library.sound.empty()) continue;
            std::vector<core::VirtualPath> candidates;
            if (library.sound_type == formats::AuxSoundType::route_for_wagon) {
                if (auto folder = core::VirtualPath::parse(route_.str() + "/SOUND")) {
                    if (auto path = folder->resolve(library.sound)) candidates.push_back(*path);
                }
            }
            if (auto folder = core::VirtualPath::parse("TRAINS/TRAINSET/" + car.folder)) {
                if (auto path = folder->resolve(library.sound)) candidates.push_back(*path);
            }
            for (const auto& candidate : candidates) {
                if (!assets::exists(*vfs_, candidate)) continue;
                auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*vfs_, candidate));
                if (!script->ok()) {
                    std::cout << trf("aux sound %s: %s", candidate.str().c_str(), script->error.c_str()) << '\n';
                    break;
                }
                car.aux_sounds.push_back({k, std::move(script), candidate, nullptr});
                break;
            }
        }
    }
    const bool in_car = (player_train && viewing_inside() && i == cab_car_) || (helped && viewing_inside() && i == engineer_car_);
    static const std::vector<std::uint32_t> none;
    const auto owner = formats::SoundOwner::player_train;
    for (auto& aux : car.aux_sounds) {
        const auto& library = libraries[aux.library];
        auto* pending = aux.library < sounds_of(car).aux_triggers.size() ? &sounds_of(car).aux_triggers[aux.library] : nullptr;
        const auto codes = pending ? std::span<const std::uint32_t>(*pending) : std::span<const std::uint32_t>(none);
        // F3 (the view from the first or last car) of the driven train: the
        // cab's ЭПК whistle all the same, a little quieter. Made with the
        // first update and held (SoundInstance::hold) out of that view, the
        // codes kept: a whistle started in the cab sounds in F3, and one
        // released in the cab no longer goes on there (testers 2026-12-05,
        // the ЭП20's БЛОК: silent in the cab, whistling outside for ever).
        const bool car_view = player_train && car_view_ != CarView::off && i == cab_car_ && library.sound_single_wagon;
        if (player_train && library.sound_single_wagon) {
            if (!aux.alerts_tried) {
                aux.alerts_tried = true;
                aux.alert_script = epk_alert_script(*aux.script);
                if (const auto* group = aux.alert_script ? aux.alert_script->select_group(owner) : nullptr) {
                    auto lookup = [this, path = aux.path](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
                        const auto file = audio::find_sound_file(*vfs_, path, name);
                        return file ? bank_->get(*file) : nullptr;
                    };
                    aux.alerts = std::make_unique<audio::SoundInstance>(aux.alert_script, *group, owner, std::move(lookup),
                                                                        static_cast<std::uint32_t>(7919u * (i + 1) + aux.library));
                }
            }
            if (aux.alerts && car_view) {
                audio::SoundInputs heard = exterior;
                heard.camera = audio::SoundCamera::cab;
                heard.at_listener = true;
                heard.position = camera.eye();
                heard.gain = 0.6f;
                heard[formats::SoundVariable::distance] = 0.0f;
                heard.events = {};
                heard.discrete = codes;
                aux.alerts->set_category(sound_category(unit, u));
                aux.alerts->update(elapsed, heard, sound);
            } else if (aux.alerts) {
                aux.alerts->hold(codes, sound);
            }
        }
        // Made before it is first heard: a SingleWagon library's sound with
        // the camera out of its car is held (SoundInstance::hold), its codes
        // kept for when he is back, not dropped (an ЭПК whistle released
        // outside went on in the cab). A train nobody drives or helps on
        // has none: no one comes into its cab.
        if (library.sound_single_wagon && !in_car && !player_train && !helped) {
            if (aux.instance && aux.instance->active()) aux.instance->stop(sound);
            if (pending) pending->clear();
            continue;
        }
        if (!aux.instance) {
            const auto* group = aux.script->select_group(owner);
            if (!group) {
                if (pending) pending->clear();
                continue;
            }
            auto lookup = [this, path = aux.path](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
                const auto file = audio::find_sound_file(*vfs_, path, name);
                return file ? bank_->get(*file) : nullptr;
            };
            aux.instance = std::make_unique<audio::SoundInstance>(aux.script, *group, owner, std::move(lookup),
                                                                  static_cast<std::uint32_t>(7907u * (i + 1) + aux.library));
            aux.instance->preload();
            if (sound_trace())
                aux.instance->set_trace((u == 0 ? std::string() : "train " + std::to_string(u + 1) + " ") + "car " + std::to_string(i + 1)
                                        + " " + car.definition->name + " library " + library.name);
        }
        if (library.sound_single_wagon && !in_car) {
            aux.instance->hold(codes, sound);
            if (pending) pending->clear();
            continue;
        }
        audio::SoundInputs inputs = exterior;
        inputs.camera = player_train || helped ? sound_camera() : audio::SoundCamera::external;
        const auto here = pose(unit, i);
        const glm::vec3 centre = (here.front + here.rear) * 0.5f;
        glm::vec3 forward = here.front - here.rear;
        forward = glm::length(forward) > 1e-3f ? glm::normalize(forward) : glm::vec3(0.0f, 0.0f, 1.0f);
        const glm::vec3 up(0.0f, 1.0f, 0.0f);
        glm::vec3 right = glm::cross(up, forward);
        right = glm::length(right) > 1e-3f ? glm::normalize(right) : glm::vec3(1.0f, 0.0f, 0.0f);
        const auto& offset = library.sound_position;
        const glm::vec3 at = centre + right * offset[0] + up * offset[1] + forward * offset[2];
        const float distance = glm::distance(camera.eye(), at);
        inputs[formats::SoundVariable::distance] = library.sound_type == formats::AuxSoundType::ambient ? 0.0f : distance;
        // No fading: heard at the listener (the distance still activates it).
        // RTS places no sound: one that is not external does not fade with
        // distance, in any train.
        inputs.at_listener = library.sound_type == formats::AuxSoundType::ambient || !library.sound_external;
        inputs.position = inputs.at_listener ? camera.eye() : at;
        // A library sound placed in the car the engineer is in passes from
        // its own room to his (0x44AB7C: objects with a place in the car,
        // 0x56DC3C flag 0x40); the others as anything outside.
        if (listener_cab_ && u == 0 && i == engineer_car_ && library.sound_type != formats::AuxSoundType::ambient) {
            const bool turned = listener_cab_->turned();
            const float x = turned ? -offset[0] : offset[0], z = turned ? -offset[2] : offset[2];
            const int room = listener_cab_->acoustics().room_at(x, z);
            if (room != audio::InteriorAcoustics::outside) inputs.gain = listener_cab_->sound_transmission(room, listener_room_);
        }
        const auto t = unit.host_train;
        const std::array<float, 8>* vars = nullptr;
        if (helped) {
            const auto& o = streamed->second;
            vars = library.sound_own_stack ? (aux.library < o.aux_sound.size() ? &o.aux_sound[aux.library].vars : nullptr) : &o.sms_ext;
        } else {
            const auto& sounds = sounds_of(car);
            vars = library.sound_own_stack ? (aux.library < sounds.aux_vars.size() ? &sounds.aux_vars[aux.library] : nullptr)
                                           : sounds.vars ? &*sounds.vars : nullptr;
        }
        if (vars) {
            for (int k = 0; k < 8; ++k)
                inputs.variables[static_cast<std::size_t>(formats::SoundVariable::variable1) + static_cast<std::size_t>(k)] =
                    (*vars)[static_cast<std::size_t>(k)];
        }
        inputs.events = {};
        inputs.discrete = pending ? std::span<const std::uint32_t>(*pending) : std::span<const std::uint32_t>(none);
        aux.instance->set_category(sound_category(unit, u));
        aux.instance->update(elapsed, inputs, sound);
        if (pending) pending->clear();
    }
}

// The cab sound (RTSCabinSound, docs/sound.md) of the engine the player
// drives: its own SMS, the DLL's cab triggers and Var1..Var8, heard at the
// driver's seat. Its streams' CabCam activation keeps it silent outside.
void TrainView::update_cab_sound(Unit& unit, const std::size_t u, const std::size_t i, const audio::SoundInputs& exterior,
                                 const float elapsed, const ViewerCamera& camera, audio::AudioEngine& sound) {
    auto& car = unit.cars[i];
    // The cab he drives from, and the cab or salon he stands in (RTS: the
    // car the camera is in): an ЭД4М's motor and trailer cars, without a
    // DLL, had no cab script playing, and their salons' doors (308 / 309,
    // 310 / 311 to it) were silent (testers 2026-11-29).
    const bool mine = aboard(unit, u) && (i == cab_car_ || (visit_cab_ && i == engineer_car_));
    // The player's other engines with a DLL keep their cab sound, silent:
    // what their DLLs post to it waits (RTS's queue of a sound object that
    // is off, 0x4A8284), so the loops the second section's DLL started long
    // before (its fans, the compressor) go on when the engineer drives from
    // there (testers 2026-11-15: its cab was nearly silent).
    const bool kept = !mine && u == 0 && unit.role == Role::driven && dll_car(0, i) && !car.definition->cab_sound.empty();
    if (!mine && !kept) {
        if (car.cab_sound) {
            car.cab_sound->stop(sound);
            car.cab_sound.reset();
        }
        sounds_of(car).cab_triggers.clear();
        return;
    }
    if (!car.cab_script_tried && !car.definition->cab_sound.empty()) {
        car.cab_script_tried = true;
        std::vector<core::VirtualPath> candidates;
        if (auto folder = core::VirtualPath::parse("TRAINS/TRAINSET/" + car.folder + "/SOUND")) {
            if (auto path = folder->resolve(car.definition->cab_sound)) candidates.push_back(*path);
        }
        if (auto folder = core::VirtualPath::parse("TRAINS/TRAINSET/" + car.folder)) {
            if (auto path = folder->resolve(car.definition->cab_sound)) candidates.push_back(*path);
        }
        if (auto global = core::VirtualPath::parse("SOUND")->resolve(car.definition->cab_sound)) candidates.push_back(*global);
        for (const auto& candidate : candidates) {
            if (!assets::exists(*vfs_, candidate)) continue;
            auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*vfs_, candidate));
            if (!script->ok()) break;
            car.cab_script = script;
            car.cab_script_path = candidate;
            break;
        }
    }
    if (car.cab_script && !car.cab_sound) {
        const auto owner = formats::SoundOwner::player_train;
        if (const auto* group = car.cab_script->select_group(owner)) {
            auto lookup = [this, path = car.cab_script_path](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
                const auto file = audio::find_sound_file(*vfs_, path, name);
                return file ? bank_->get(*file) : nullptr;
            };
            car.cab_sound = std::make_unique<audio::SoundInstance>(car.cab_script, *group, owner, std::move(lookup), 104729u);
            car.cab_sound->preload();
            // OPENRTS_SOUND_TRACE: what its streams do, in the log.
            if (sound_trace()) car.cab_sound->set_trace("cab " + car.definition->name + " (" + car.cab_script_path.str() + ")");
        }
    }
    if (!car.cab_sound) {
        sounds_of(car).cab_triggers.clear();
        return;
    }
    if (kept) {
        // Its CabCam streams off (the passenger camera) and nothing heard of
        // one without an Activation; its triggers and variables kept.
        audio::SoundInputs inputs = exterior;
        inputs.camera = audio::SoundCamera::passenger;
        inputs.gain = 0.0f;
        if (const auto& vars = sounds_of(car).cab_vars) {
            for (int k = 0; k < 8; ++k)
                inputs.variables[static_cast<std::size_t>(formats::SoundVariable::variable1) + static_cast<std::size_t>(k)] =
                    (*vars)[static_cast<std::size_t>(k)];
        }
        inputs.events = {};
        inputs.discrete = sounds_of(car).cab_triggers;
        car.cab_sound->set_category(sound_category(unit, u));
        car.cab_sound->update(elapsed, inputs, sound);
        sounds_of(car).cab_triggers.clear();
        return;
    }
    audio::SoundInputs inputs = exterior;
    inputs.camera = sound_camera();
    // The cab script is the cab's own: RTS sets its volume itself (0x44B6B4),
    // without the outside share. With the head out of a window it keeps
    // playing, only its streams allowed there (AllowStreamOnWindowCamera).
    inputs.gain = 1.0f;
    if (engineer_.heading_out() && engineer_car_ == i && u == 0) {
        inputs.camera = audio::SoundCamera::cab;
        inputs.window = true;
    }
    // SoundSources: each point's volume times what reaches the listener's
    // room from its room, and its distance (0x44B6B4). RTS takes the points
    // in the car and turns them with a turned cab; the listener here is in
    // the cab's own frame (update_listener: the turn is in its placement), so
    // the points are taken as written. Turned again, a turned cab's points
    // went to its back wall: the ЭД9М's rear cab heard its reverser,
    // controller and switches muffled (testers 2026-11-18).
    source_levels_.clear();
    if (listener_cab_ && engineer_car_ == i && u == 0) {
        for (const auto& point : car.cab_sound->group().sources) {
            const glm::vec3 at{point.x, point.y, point.z};
            const int room = listener_cab_->acoustics().room_at(at.x, at.z);
            source_levels_.push_back({.level = point.volume * listener_cab_->sound_transmission(listener_room_, room),
                                      .distance = glm::distance(at, listener_local_)});
        }
    }
    inputs.sources = source_levels_;
    const bool inside = inputs.camera != audio::SoundCamera::external;
    // Heard at the seat when inside, at the cab end of the body otherwise.
    if (inside) {
        inputs.position = camera.eye();
        inputs.at_listener = true;
    }
    inputs[formats::SoundVariable::distance] = inside ? 0.0f : glm::distance(camera.eye(), inputs.position);
    const auto* helper_out = helping_ ? interior_output(i) : nullptr;
    const auto& cab_vars = sounds_of(car).cab_vars;
    if (const auto* vars = helper_out ? &helper_out->sms_cab : cab_vars ? &*cab_vars : nullptr) {
        for (int k = 0; k < 8; ++k)
            inputs.variables[static_cast<std::size_t>(formats::SoundVariable::variable1) + static_cast<std::size_t>(k)] =
                (*vars)[static_cast<std::size_t>(k)];
    }
    inputs.discrete = sounds_of(car).cab_triggers;
    car.cab_sound->set_category(sound_category(unit, u));
    car.cab_sound->update(elapsed, inputs, sound);
    sounds_of(car).cab_triggers.clear();
}

void TrainView::submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const SubmitView& view) {
    OPENRTS_ZONE("trains: submit");
    screen_batches_.clear();
    screen_planes_.clear();
    scene_displays_.clear();
    drawn_cars_.clear();
    cab_to_scene_.reset();
    cab_focus_.reset();
    cab_room_.reset();
    if (!placed()) return;
    const float t = alpha();
    // The air is read at the simulation's 20 Hz, while the cab is drawn at
    // the display's rate: blend it between the two steps as the DLL's own
    // displays are blended, or the needles step (testers: a gauge jumped
    // from 5 to 0 instead of falling over half a second).
    const auto air_for = [&](const Unit& unit, const std::size_t car) -> std::optional<CabView::AirGauges> {
        auto air = air_gauges(unit, car);
        if (!air || &unit != &units_.front() || car != cab_car_ || !cab_air_before_valid_) return air;
        const float a = alpha();
        const auto between = [a](const float before, const float now) { return before + (now - before) * a; };
        air->pipe = between(cab_air_before_.pipe, air->pipe);
        air->cylinder = between(cab_air_before_.cylinder, air->cylinder);
        air->main_reservoir = between(cab_air_before_.main_reservoir, air->main_reservoir);
        if (cab_air_before_.equalising >= 0.0f && air->equalising >= 0.0f)
            air->equalising = between(cab_air_before_.equalising, air->equalising);
        return air;
    };
    std::vector<renderer::NodeAdjustment> adjustments;
#ifdef OPENRTS_HAS_RMLUI
    // A car's displays' built-in variables (docs/train-displays.md): its
    // train's once a frame, then its own; only for a shape with displays.
    std::unordered_map<const Unit*, DisplayInputs> train_inputs;
    const double steady_now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto display_inputs = [&](const Unit& of, const std::size_t index) {
        auto [slot, fresh] = train_inputs.try_emplace(&of);
        auto& in = slot->second;
        if (fresh) {
            const auto& train = *of.train;
            in.train = of.name;
            in.speed_kmh = static_cast<float>(std::abs(train.speed()) * 3.6);
            in.clock = display_clock_;
            in.cars = static_cast<std::uint32_t>(of.cars.size());
            if (limits_) {
                const auto limit = limit_of(of);
                in.limit_kmh = limit.current > 0.0f ? limit.current * 3.6f : 0.0f;
                if (limit.ahead > 0.0f && std::abs(limit.ahead - limit.current) > 0.1f) {
                    in.limit_ahead_kmh = limit.ahead * 3.6f;
                    in.limit_ahead_m = static_cast<float>(limit.ahead_distance);
                }
                in.ordinate = limits_->ordinate(train);
            }
            // No post near behind it: the player's train has the КЛУБ's
            // coordinate from the DLLs' feed (its leading end's).
            if (!in.ordinate && &of == &units_.front() && legacy_ && legacy_->driver()) {
                if (const auto& milepost = legacy_->driver()->route_feed().milepost(); milepost.known) {
                    const auto* progress = dispatcher_ ? dispatcher_->progress(train.id()) : nullptr;
                    in.ordinate = simulation::car_milepost(milepost, !progress || progress->front_leads ? train.length() : 0.0);
                }
            }
            if (signals_) {
                if (const auto next = signals_->ahead(train); next.valid) {
                    in.signal = true;
                    // Its top light as drawn (a flashing yellow CLEAR_2 is
                    // yellow; 2026-12-21), red / white for the stop and
                    // call-on aspects.
                    in.signal_colour = signal_looks(signals_, next).colour;
                    in.signal_m = static_cast<float>(next.distance);
                    in.signal_kmh = next.speed > 0.0f ? next.speed * 3.6f : 0.0f;
                }
            }
            // The cab's locomotive signal (Cabin::Signal.Aspect[0]): the
            // player's train's, out while the ALSN is off.
            if (&of == &units_.front() && legacy_) {
                const auto driven = driven_car();
                if (const auto* out = driven < of.cars.size() ? legacy_->output(driven) : nullptr; out && out->has_engine) {
                    const auto a = out->cab_aspect;
                    const bool lit = out->engine.alsn_on != 0 && a < 8;
                    in.cab_signal_code = lit ? static_cast<std::int32_t>(a) : 8;
                    in.cab_signal = !lit ? "" : a == 0 ? "К" : a == 1 ? "КЖ" : a == 2 ? "Б" : a <= 5 ? "Ж" : "З";
                }
            }
            auto& station = display_stations_[&of];
            if (steady_now - station.at >= 1.0) {
                station.at = steady_now;
                const auto ahead = stations_ahead(of);
                station.name = ahead.empty() ? std::string{} : ahead.front().name;
                station.distance = ahead.empty() ? 0.0 : ahead.front().distance;
            }
            in.station = station.name;
            in.station_m = static_cast<float>(station.distance);
        }
        DisplayInputs car_in = in;
        car_in.car = static_cast<std::uint32_t>(index + 1);
        if (index < of.cars.size()) {
            const auto& car = of.cars[index];
            car_in.car_uid = car.uid;
            if (car.definition) {
                car_in.car_name = car.definition->name;
                using K = formats::WagonKind;
                const auto kind = car.definition->engine ? K::engine : car.definition->kind;
                car_in.car_kind = kind == K::engine ? "engine" : kind == K::passenger ? "passenger" : kind == K::freight ? "freight"
                                  : kind == K::tender ? "tender" : "";
            }
            if (const auto& states = of.train->cars(); index < states.size()) {
                const auto& c = states[index];
                car_in.pipe = c.pipe;
                car_in.cylinder = c.cylinder;
                car_in.auxiliary = c.auxiliary;
                car_in.main_reservoir = c.main_reservoir;
                car_in.line_voltage = (std::max)(c.line_voltage, 0.0f);
                car_in.line_current = c.line_current;
                car_in.gradient = std::tan(c.pitch) * 1000.0f;
            }
            const auto u = static_cast<std::size_t>(&of - units_.data());
            car_in.equalising = equalising_of(u, index);
            if (car.cargo) {
                car_in.load_percent = car.cargo->fill_percent();
                car_in.load_mass = car.cargo->load_mass() * 0.001f;
            }
            for (const auto& door : doors_of(car).doors) {
                if (door.group == 1) car_in.doors_right = (std::max)(car_in.doors_right, door.open);
                if (door.group == 2) car_in.doors_left = (std::max)(car_in.doors_left, door.open);
            }
        }
        return car_in;
    };
    // A display drawn on triangles: into the scene's coordinates.
    const auto keep_surfaces = [&](std::vector<DisplaySurface>& surfaces, const glm::mat4& to_scene) {
        for (auto& surface : surfaces) {
            for (auto& v : surface.vertices) v.position = glm::vec3{to_scene * glm::vec4{v.position, 1.0f}};
            scene_displays_.push_back({.view = surface.view, .vertices = std::move(surface.vertices), .glow = surface.glow});
        }
    };
#endif
    for (auto& unit : units_) {
    if (unit.current.empty()) continue;
#ifdef OPENRTS_HAS_RMLUI
    // Its DLLs' display variables, lists and drawings (openrts_ts.h): a
    // train's to every car.
    if (displays_) {
        const auto u = static_cast<std::size_t>(&unit - units_.data());
        for (std::size_t i = 0; i < unit.cars.size(); ++i) {
            const auto* out = dll_output(u, i);
            if (!out) continue;
            const auto each = [&](const std::uint8_t train, const auto& apply) {
                if (train) {
                    for (const auto& other : unit.cars) apply(other.key);
                } else {
                    apply(unit.cars[i].key);
                }
            };
            for (const auto& v : out->display_variables) {
                if (v.kind == dllhost::display_list_size) {
                    const auto size = static_cast<std::size_t>(std::clamp(v.number, 0.0, 256.0));
                    each(v.train, [&](const std::uint32_t key) { displays_->set_list_size(key, v.display, v.variable, size); });
                    continue;
                }
                const DisplayValue value{.number = v.kind == dllhost::display_number,
                                         .figure = v.number,
                                         .text = v.text,
                                         .boolean = v.kind == dllhost::display_bool};
                if (v.index >= 0) {
                    each(v.train, [&](const std::uint32_t key) {
                        displays_->set_list_value(key, v.display, v.variable, static_cast<std::size_t>(v.index), v.field, value);
                    });
                } else {
                    each(v.train, [&](const std::uint32_t key) { displays_->set_value(key, v.display, v.variable, value); });
                }
            }
            for (const auto& canvas : out->display_canvases)
                each(canvas.train, [&](const std::uint32_t key) { displays_->set_canvas(key, canvas.display, canvas.commands); });
        }
    }
#endif
    const auto& states = unit.train->cars();
    for (std::size_t i = 0; i < unit.cars.size() && i < unit.current.size() && i < states.size(); ++i) {
        auto& car = unit.cars[i];
        auto* model = library.find(car.shape);
        const bool engineer_here = viewing_inside() && &unit == &units_.front() && i == engineer_car_;
        // The cab is drawn even when the car's own shape is missing.
        if (!model && !engineer_here) continue;
        const auto body = body_pose(unit, i, !engineer_here);
        if (!body) continue;
        const auto& here = body->here;
        const auto& state = states[i];
        const float body_heading = body->heading;
        const auto& transform = body->transform;
        // Out of view (or too far): nothing, or its shadow without a pose.
        if (!engineer_here) {
            const auto bounds = model->bounds();
            const glm::vec3 centre{transform * glm::vec4{bounds.center, 1.0f}};
            if (view.draw_distance > 0.0f) {
                const float dx = centre.x - view.eye.x, dz = centre.z - view.eye.z;
                const float limit = view.draw_distance + bounds.radius;
                if (dx * dx + dz * dz > limit * limit) continue;
            }
            if (view.frustum && !view.frustum->intersects_sphere(centre, bounds.radius)) {
                if (view.shadow_range > 0.0f && glm::distance(centre, view.eye) - bounds.radius < view.shadow_range) {
                    renderer.submit_shadow_caster(*model, transform);
                }
                continue;
            }
        }
        if (model) {
            const auto box = model->bounds();
            drawn_cars_.push_back({.key = car.key, .transform = transform, .low = box.min, .high = box.max});
        }
        const auto* inside = viewing_inside() && &unit == &units_.front() && i == engineer_car_ ? engineer_cab() : nullptr;
        if (inside) {
            // In the cab: the cab shape instead of the body (RTS hides the
            // exterior unless the engine says DoNotHideExtInCabin); the body
            // until the cab shape is there.
            if (auto* cab_model = library.find(inside->shape()); cab_model && inside->bound()) {
                adjustments.clear();
                const CabView::Blend blend{&cab_switch_frames_before_, &cab_display_values_before_, alpha(),
                                           legacy_ ? legacy_->dragged_switch() : std::nullopt};
                const auto gauges = air_for(unit, i);
                inside->adjustments(&unit == &units_.front() ? cab_state(i) : nullptr, adjustments, signal_aspect(unit),
                                    i == cab_before_car_ ? &blend : nullptr, gauges ? &*gauges : nullptr);
                const glm::mat4 to_scene = transform * inside->placement();
                // TextureChanges a DLL switched on (TexChange SetState): the
                // cab's image TexID drawn as the change's file. With Change 1
                // or 2 RTS also draws its primitives unlit while it is on
                // (0x51514C -> 0x4AC17C, prim_state flag 0x100): the lit
                // variant (the 2ЭС6's gauges, a ЧС7's КЛУБ keys, a ТЭП70БС's
                // or ЧС4т's night cab textures) is its own light, not lit by
                // the dark cab (testers 2026-12-13: backlights and the
                // "texture lighting" dim at night).
                std::vector<renderer::TextureOverride> textures;
                if (const auto* out = &unit == &units_.front() ? interior_output(i) : nullptr) {
                    const auto& changes = inside->description().texture_changes;
                    for (std::size_t k = 0; k < changes.size() && k < out->tex_changes.size(); ++k) {
                        if (out->tex_changes[k] == 0 || changes[k].file.empty()) continue;
                        const auto path = inside->shape_file().parent().resolve(changes[k].file);
                        if (!path) continue;
                        auto& texture = cab_textures_[path->key()];
                        if (!texture) texture = renderer.texture(*vfs_, *path);
                        const bool unlit = changes[k].values[0] == 1 || changes[k].values[0] == 2;
                        if (texture) textures.push_back({.image = changes[k].texture, .texture = texture, .unlit = unlit});
                    }
                }
                const auto texture_changes = textures.size();
#ifdef OPENRTS_HAS_RMLUI
                // Its displays drawn by RmlUi (docs/train-displays.md); the
                // player's mouse works those of his own train's cab.
                if (displays_ && displays_->has_displays(inside->shape_file())) {
                    std::vector<DisplaySurface> surfaces;
                    displays_->add_overrides(car.key, inside->shape_file(), *cab_model, display_inputs(unit, i), renderer, textures,
                                             DisplayPlacing{.adjustments = adjustments, .surfaces = &surfaces, .clickable = &unit == &units_.front()});
                    keep_surfaces(surfaces, to_scene);
                }
#endif
                // RTS draws the cab in object pass 3 (0x438D50).
                renderer.submit(*cab_model, to_scene, adjustments, textures, renderer::ObjectPass::last);
                cab_texture_changes_ = texture_changes;
                cab_to_scene_ = to_scene;
                if (const auto box = cab_model->bounds(); box.max.x > box.min.x)
                    cab_room_ = renderer::LightShaftRoom{.to_room = glm::inverse(to_scene), .lower = box.min, .upper = box.max};
                if (engineer_.mode() != Engineer::Mode::seated) {
                    // On foot (in a salon, the ED9M's head car's too, or the
                    // cab away from the desk): the whole room, the shape's
                    // box, fixed while he walks. The desk's 4.5 m round the
                    // eye left the rest of a 25 m car to lamps shining
                    // through its walls, and the sphere moving on every
                    // metre made their shadows come in steps.
                    const auto box = cab_model->bounds();
                    cab_focus_ = renderer::ShadowFocus{
                        .centre = glm::vec3{to_scene * glm::vec4{box.center, 1.0f}},
                        .radius = std::clamp(box.radius, 4.5f, 16.0f),
                        .axis = glm::vec3{to_scene[2]},
                    };
                    cab_focus_anchor_.reset();
                } else {
                    // 4.5 m around the eye: the desk, the windows and the
                    // seat; the rest of the cab is left to the cascades.
                    constexpr float focus_radius = 4.5f;
                    const glm::vec3 eye_in_cab{glm::inverse(to_scene) * glm::vec4{view.eye, 1.0f}};
                    if (!cab_focus_anchor_ || cab_focus_cab_ != inside || glm::distance(*cab_focus_anchor_, eye_in_cab) > 1.0f) {
                        cab_focus_anchor_ = eye_in_cab;
                        cab_focus_cab_ = inside;
                    }
                    cab_focus_ = renderer::ShadowFocus{
                        .centre = glm::vec3{to_scene * glm::vec4{*cab_focus_anchor_, 1.0f}},
                        .radius = focus_radius,
                        .axis = glm::vec3{to_scene[2]},
                    };
                }
                if (auto* cab = engineer_cab()) {
                    const auto first = screen_batches_.size();
                    const auto first_plane = screen_planes_.size();
                    cab->screens(cab_state(i), frame_elapsed_, screen_batches_, &screen_planes_);
                    for (auto b = first; b < screen_batches_.size(); ++b) {
                        for (auto& v : screen_batches_[b].vertices) v.position = glm::vec3{to_scene * glm::vec4{v.position, 1.0f}};
                    }
                    const auto place = [&](glm::vec3& p) { p = glm::vec3{to_scene * glm::vec4{p, 1.0f}}; };
                    for (auto p = first_plane; p < screen_planes_.size(); ++p) {
                        place(screen_planes_[p].top_left);
                        place(screen_planes_[p].top_right);
                        place(screen_planes_[p].bottom_right);
                    }
                }
                // RTS 0x438D50: the exterior comes back with the head out of
                // the window; DoNotHideExtInCabin keeps it in the cab,
                // DoNotHideExtInSalon in a passenger car's salon.
                const bool keep = inside->salon() ? car.definition->keep_exterior_in_salon != 0
                                                  : car.definition->engine && car.definition->engine->keep_exterior_in_cab != 0;
                if (!engineer_.heading_out() && !keep) {
                    // openRTS: through an open passage door his car's half
                    // of the gangway (its outside between its end wall and
                    // the next car's), no shadow (ModelPortal).
                    if (model && !neighbour_rooms_now_.empty()) {
                        adjustments.clear();
                        for (const auto node : car.still_nodes) adjustments.push_back({.matrix = node, .frame = 0.0f});
                        add_door_frames(car, adjustments);
                        for (const auto node : car.interior_part_nodes) adjustments.push_back({.matrix = node, .hidden = true});
                        for (const auto& room : neighbour_rooms_now_) {
                            renderer.submit(*model, transform, adjustments);
                            renderer.set_portal(static_cast<std::int32_t>(9 + room.portal));
                        }
                    }
                    continue;
                }
            }
        }
        if (!model) continue;

        adjustments.clear();
        for (const auto node : car.still_nodes) adjustments.push_back({.matrix = node, .frame = 0.0f});
        // Wheels turn by the distance their bogie's wheels rolled (they stand
        // while it slides, юз), interpolated like the body.
        const double radius = car.definition->wheel_radius > 0.05f ? car.definition->wheel_radius : 0.5;
        float bogie_angle[2]{};
        for (std::size_t b = 0; b < 2; ++b) {
            const double rolled = i < unit.current_rolled.size() && i < unit.previous_rolled.size()
                ? unit.previous_rolled[i][b] + (unit.current_rolled[i][b] - unit.previous_rolled[i][b]) * t
                : state.rolled[b];
            bogie_angle[b] = static_cast<float>(std::fmod(rolled / radius, 2.0 * pi)) * (car.flipped ? -1.0f : 1.0f);
        }
        // The body's move on its springs taken back: wheels and bogies stay
        // on the rails under it.
        const bool moved = body->motion != glm::mat4{1.0f};
        const glm::mat4 back = moved ? glm::inverse(body->motion) : glm::mat4{1.0f};
        const auto on_rails = [&](const glm::mat4& rest) { return glm::inverse(rest) * back * rest; };
        for (std::size_t w = 0; w < car.wheels.size(); ++w) {
            // Its bogie by where it stands: the shape's front half (+Z, the
            // car's own front) is bogie 0.
            const std::size_t bogie = w < car.wheel_rest.size() && car.wheel_rest[w][3].z < 0.0f ? 1 : 0;
            // And what it spun slipping (along the car's own front, as the run here).
            const float spun = w < car.wheel_spin.size() ? car.wheel_spin[w] : 0.0f;
            const auto turn = glm::rotate(glm::mat4{1.0f}, bogie_angle[bogie] + spun, glm::vec3{1.0f, 0.0f, 0.0f});
            const bool loose = moved && w < car.wheel_loose.size() && car.wheel_loose[w];
            adjustments.push_back({.matrix = car.wheels[w], .local = loose ? on_rails(car.wheel_rest[w]) * turn : turn});
        }
        if (car.pantograph_frames > 1) {
            const auto& rise = pantographs_of(car).rise;
            const float last = static_cast<float>(car.pantograph_frames - 1u);
            for (const auto& [node, number] : car.pantograph_nodes) {
                adjustments.push_back({.matrix = node, .frame = rise[number - 1u] * last});
            }
        }
        add_door_frames(car, adjustments);
        // A wheel chock is drawn only while it lies at its end of the car
        // (the chock flags go by the train's front: a turned car's shape
        // front is the train's rear).
        for (const auto& [node, shape_front] : car.chock_nodes) {
            const auto chock = shape_front != car.flipped ? simulation::chock_front : simulation::chock_rear;
            if ((state.chocks & chock) == 0) adjustments.push_back({.matrix = node, .hidden = true});
        }
        // The hoses, end cocks, cables, handbrake and coupler lock in the
        // frame of their state (their own shapes drawn below).
        step_state_parts(car, state);
        for (const auto& part : car.state_parts) {
            if (part.shape) continue;
            for (const auto node : part.nodes) {
                if (part.frame) adjustments.push_back({.matrix = node, .frame = *part.frame});
                else adjustments.push_back({.matrix = node, .hidden = true});
            }
        }
        // Its outside seen from its own cab (DoNotHideExtInCabin, the head
        // out of the window): its simple insides left out (RTS 0x438D50),
        // the cab's own are there.
        if (inside) {
            for (const auto node : car.interior_part_nodes) adjustments.push_back({.matrix = node, .hidden = true});
        }
        for (std::size_t k = 0; k < car.bogies.size(); ++k) {
            const auto& [matrix, shape_front] = car.bogies[k];
            // A bogie follows the track heading at its own position.
            const bool train_front = shape_front != car.flipped;
            float delta = wrap_angle((train_front ? here.front_heading : here.rear_heading) - body_heading);
            if (std::abs(delta) > 0.5f) delta = wrap_angle(delta + pi); // a heading along the node's other direction
            if (std::abs(delta) > 0.5f) delta = 0.0f;
            const auto turn = glm::rotate(glm::mat4{1.0f}, delta, glm::vec3{0.0f, 1.0f, 0.0f});
            adjustments.push_back({.matrix = matrix, .local = moved && k < car.bogie_rest.size() ? on_rails(car.bogie_rest[k]) * turn : turn});
        }
        // Its hatches opened, its body tipped (LoadingAnimation, cargo_view.hpp).
        if (car.cargo && car.cargo->opening > 0.0f) cargo_node_adjustments(*car.cargo, *model, adjustments);
        // Its displays drawn by RmlUi over their images (a destination
        // board; docs/train-displays.md).
        std::vector<renderer::TextureOverride> shown;
#ifdef OPENRTS_HAS_RMLUI
        if (displays_ && displays_->has_displays(car.shape)) {
            std::vector<DisplaySurface> surfaces;
            displays_->add_overrides(car.key, car.shape, *model, display_inputs(unit, i), renderer, shown,
                                     DisplayPlacing{.adjustments = adjustments, .surfaces = &surfaces});
            keep_surfaces(surfaces, transform);
        }
#endif
        if (mod_nodes_ && i < unit.train->cars().size()) mod_nodes_(unit.train->cars()[i].id.value, *model, adjustments);
        if (shown.empty()) {
            renderer.submit(*model, transform, adjustments);
        } else {
            renderer.submit(*model, transform, adjustments, shown);
        }
        if (mod_colours_ && i < unit.train->cars().size()) mod_colours_(unit.train->cars()[i].id.value, renderer);
        // openRTS: the next car's salon or cab seen through the open passage
        // door of the car he is in (update_neighbour_rooms): only through the
        // doorway, and the car's outside everywhere but there.
        if (&unit == &units_.front()) {
            for (const auto& room : neighbour_rooms_now_) {
                if (room.car != i) continue;
                const auto* room_cab = car_cab(0, i, false);
                auto* room_model = room_cab ? library.find(room_cab->shape()) : nullptr;
                if (!room_model || !room_cab->bound()) continue;
                const auto code = static_cast<std::int32_t>(room.portal + 1);
                renderer.set_portal(-code);
                std::vector<renderer::NodeAdjustment> room_adjustments;
                const auto room_gauges = air_for(unit, i);
                room_cab->adjustments(cab_state(i), room_adjustments, signal_aspect(unit), nullptr, room_gauges ? &*room_gauges : nullptr);
                renderer.submit(*room_model, transform * room_cab->placement(), room_adjustments);
                renderer.set_portal(code);
            }
        }
        // The chocks of their own shape, at the ends that have one.
        for (const auto& chock : car.chock_shapes) {
            const auto end = chock.shape_front != car.flipped ? simulation::chock_front : simulation::chock_rear;
            if ((state.chocks & end) == 0 || chock.shape >= car.freight_shapes.size()) continue;
            if (auto* model = library.find(car.freight_shapes[chock.shape])) renderer.submit(*model, transform * chock.placement);
        }
        // The state parts of their own shape (a tail disc), while their
        // state shows them; their ChildNodes in it at the state's frame.
        for (auto& part : car.state_parts) {
            if (!part.shape || !part.frame || *part.shape >= car.freight_shapes.size()) continue;
            auto* own = library.find(car.freight_shapes[*part.shape]);
            if (!own) continue;
            if (!part.found && own->rig()) {
                part.found = true;
                const auto& rig = *own->rig();
                const auto under = [&](std::size_t m, const std::size_t top) {
                    for (std::size_t guard = 0; m < rig.nodes.size() && guard <= rig.nodes.size(); ++guard) {
                        if (m == top) return true;
                        const auto parent = m < rig.parents.size() ? rig.parents[m] : -1;
                        if (parent < 0) return false;
                        m = static_cast<std::size_t>(parent);
                    }
                    return false;
                };
                for (const auto& name : part.object->nodes) {
                    for (std::size_t m = 0; m < rig.nodes.size(); ++m) {
                        if (lower(rig.nodes[m].name) != lower(name)) continue;
                        for (std::size_t c = 0; c < rig.nodes.size(); ++c)
                            if (under(c, m)) part.nodes.push_back(static_cast<std::int32_t>(c));
                        break;
                    }
                }
                for (const auto& animation : rig.animations)
                    for (const auto& node : animation.nodes) {
                        if (std::find(part.nodes.begin(), part.nodes.end(), node.matrix_index) == part.nodes.end()) continue;
                        for (const auto& key : node.positions) part.last_frame = (std::max)(part.last_frame, static_cast<float>(key.frame));
                        for (const auto& key : node.rotations) part.last_frame = (std::max)(part.last_frame, static_cast<float>(key.frame));
                    }
            }
            if (part.nodes.empty()) {
                renderer.submit(*own, transform * part.placement);
                continue;
            }
            std::vector<renderer::NodeAdjustment> posed;
            for (const auto node : part.nodes) posed.push_back({.matrix = node, .frame = *part.frame});
            renderer.submit(*own, transform * part.placement, posed);
        }
        // FreightAnim: objects fastened to the car, at FreightAnimPosition.
        for (std::size_t k = 0; k < car.freight_shapes.size() && k < car.freight.size(); ++k) {
            if (car.freight_shapes[k].str().empty()) continue;
            auto* freight = library.find(car.freight_shapes[k]);
            if (!freight) continue;
            const auto& p = car.freight[k].position;
            renderer.submit(*freight, transform * glm::translate(glm::mat4{1.0f}, glm::vec3{p[0], p[1], p[2]}));
        }
        // The .wag's FreightAnim, where the car's shape is.
        if (car.wag_freight && *car.wag_freight < car.freight_shapes.size()) {
            if (auto* freight = library.find(car.freight_shapes[*car.wag_freight])) renderer.submit(*freight, transform);
        }
        // Cargo loaded at pickups: its piles and objects (cargo_view.hpp).
        car.cargo_paths.clear();
        if (car.cargo && !car.cargo->empty() && cargo_catalog_) {
            for (const auto& draw : cargo_draws(*cargo_catalog_, *car.cargo)) {
                car.cargo_paths.push_back(draw.path);
                if (auto* piece = library.find(draw.path)) {
                    renderer.submit(*piece, transform * draw.local);
                } else {
                    cargo_wanted_.push_back(draw.path);
                }
            }
        }
    }
    }
}

TrainView::BodyOffset TrainView::body_sway(const Unit& unit, const std::size_t i) const {
    if (i < unit.current_body.size()) {
        const auto& now = unit.current_body[i];
        const auto& before = i < unit.previous_body.size() ? unit.previous_body[i] : now;
        const float t = alpha();
        return {glm::mix(before.shift, now.shift, t), glm::mix(before.turn, now.turn, t)};
    }
    if (i >= unit.train->cars().size()) return {};
    const auto& car = unit.train->cars()[i];
    return {glm::vec3{car.body[0], car.body[1], car.body[2]}, glm::vec3{car.body_turn[0], car.body_turn[1], car.body_turn[2]}};
}

float TrainView::cab_sway_share(const Unit& unit) const {
    if (!unit.train || unit.train->settings().body_motion != simulation::BodyMotionModel::rts) return 1.0f;
    const float mass = rts_config_value(rts_config_, "engineer.mass").value_or(90.0f);
    return mass / 180.0f;
}

glm::vec3 TrainView::sway_offset(const Unit& unit, const std::size_t i, const glm::vec3& eye) const {
    if (sway_scale_ <= 0.0f || i >= unit.cars.size() || i >= unit.train->cars().size()) return {};
    const auto rest = body_pose(unit, i, false);
    const auto moving = body_pose(unit, i, true);
    if (!rest || !moving) return {};
    const glm::vec3 carried{moving->transform * glm::inverse(rest->transform) * glm::vec4{eye, 1.0f}};
    return (carried - eye) * cab_sway_share(unit);
}

void TrainView::move_head(const Unit& unit, const std::size_t i, const float elapsed, ViewerCamera& camera) {
    const float amount = head_motion();
    if (amount <= 0.0f || i >= unit.cars.size() || i >= unit.train->cars().size()) {
        head_.started = false;
        return;
    }
    const auto& state = unit.train->cars()[i];
    // The body as the camera is carried by it (the sway slider's size).
    const glm::vec3 body = body_sway(unit, i).shift * sway_scale_ * cab_sway_share(unit);
    // At rest in a car he entered; after a long frame (a load, a hitch) not
    // thrown by it, nor snapped back to rest: until 2026-11-18 a hitch reset
    // the head, and on a stop's nod (some 8 cm and 7 degrees) the camera
    // jumped (testers: "камеру даже иногда телепортирует").
    if (!head_.started || head_car_ != unit.cars[i].key) {
        head_.reset(body);
        head_car_ = unit.cars[i].key;
    }
    // The train's own acceleration in the car's axes: towards the curve's
    // inside v^2 / R, the setting's share of it (head_curve_lean: by default
    // a half, as the body's springs count it, the cant taking the rest), and
    // along the front its acceleration.
    const glm::vec3 carried{head_curve_lean() * state.velocity * state.velocity * state.curvature, 0.0f, state.acceleration};
    if (elapsed > 0.25f) {
        head_.hold(body);
    } else {
        head_.step(body, carried, elapsed);
    }
    const auto here = pose(unit, i);
    const auto axis = here.front - here.rear;
    const float span = glm::length(axis);
    if (span < 0.01f) return;
    const float heading = std::atan2(axis.x, axis.z);
    const glm::vec3 turning{std::cos(heading), 0.0f, -std::sin(heading)};
    const auto lag = head_.lag();
    // Aside the head shifts more than it tilts (head_aside_shift).
    const glm::vec3 lag_world = turning * (lag.x * head_aside_shift) + glm::vec3{0.0f, lag.y, 0.0f} + axis / span * lag.z;
    const glm::vec3 forward{-std::sin(camera.yaw), 0.0f, -std::cos(camera.yaw)};
    const auto head = head_pose(lag_world, lag.y, forward, amount);
    // And the lean into the seat with the train's smoothed acceleration.
    const auto seat = seat_lean(head_.lean, axis / span, forward, amount);
    camera.position += head.shift + seat.shift;
    camera.head_nod = head.nod + seat.nod;
    camera.head_tilt = head.tilt;
}

std::optional<glm::mat4> TrainView::car_transform(const std::size_t car) const {
    if (units_.empty() || car >= units_[0].cars.size()) return std::nullopt;
    const auto body = body_pose(units_[0], car, false);
    if (!body) return std::nullopt;
    return body->transform;
}

std::optional<TrainView::CarPlace> TrainView::camera_in_car() const {
    if (!camera_eye_ || car_view_ != CarView::off) return std::nullopt;
    std::optional<std::pair<std::size_t, std::size_t>> at;
    if (engineer_.inside() && !units_.empty() && engineer_car_ < units_.front().cars.size()) at = std::pair{std::size_t{0}, engineer_car_};
    else if (engineer_.mode() == Engineer::Mode::on_car && outside_car_) at = find_car(*outside_car_);
    if (!at) return std::nullopt;
    const auto body = body_pose(units_[at->first], at->second, false);
    if (!body) return std::nullopt;
    const glm::mat4 to_car = glm::inverse(body->transform);
    const glm::vec3 facing = glm::mat3(to_car) * look_;
    return CarPlace{.key = units_[at->first].cars[at->second].key,
                    .at = glm::vec3{to_car * glm::vec4{*camera_eye_, 1.0f}},
                    .heading = std::atan2(facing.x, facing.z)};
}

std::optional<formats::RoutePosition> TrainView::place_in_car(const std::uint32_t key, const glm::vec3& at) const {
    const auto car = find_car(key);
    if (!car) return std::nullopt;
    const auto body = body_pose(units_[car->first], car->second, false);
    if (!body) return std::nullopt;
    return renderer::route_position(glm::vec3{body->transform * glm::vec4{at, 1.0f}}, origin_);
}

std::optional<TrainView::BodyPose> TrainView::body_pose(const Unit& unit, const std::size_t i, const bool sway) const {
    const auto& car = unit.cars[i];
    const auto& state = unit.train->cars()[i];
    auto here = pose(unit, i);
    if (const auto slid = slid_pose(unit, i)) here = *slid;
    const float ahead = state.bogie_ahead > 0.0f ? state.bogie_ahead : car.definition->length * 0.35f;
    const float behind = state.bogie_behind > 0.0f ? state.bogie_behind : car.definition->length * 0.35f;
    const auto axis = here.front - here.rear;
    const float span = glm::length(axis);
    if (span < 0.01f) return std::nullopt;
    auto centre = here.rear + axis * (behind / (ahead + behind));
    const float body_heading = std::atan2(axis.x, axis.z);
    const float up = std::asin(std::clamp(axis.y / span, -1.0f, 1.0f));
    // The body on its springs (simulation: RTS 0x4F5B34 or openRTS's
    // body_motion), in its own axes (lateral, up, along the train front):
    // shifted, and turned about a point 1.1 m above the rails (roll, pitch,
    // yaw).
    glm::mat4 motion{1.0f};
    if (sway && sway_scale_ > 0.0f) {
        const auto body = body_sway(unit, i);
        const glm::vec3 shift = body.shift * sway_scale_;
        const glm::vec3 turn = body.turn * sway_scale_;
        motion = glm::translate(glm::mat4{1.0f}, shift);
        if (turn != glm::vec3{0.0f}) {
            constexpr float pivot = 1.1f;
            motion = glm::translate(motion, glm::vec3{0.0f, pivot, 0.0f});
            motion = glm::rotate(motion, turn.z, glm::vec3{0.0f, 1.0f, 0.0f});
            motion = glm::rotate(motion, -turn.y, glm::vec3{1.0f, 0.0f, 0.0f});
            motion = glm::rotate(motion, -turn.x, glm::vec3{0.0f, 0.0f, 1.0f});
            motion = glm::translate(motion, glm::vec3{0.0f, -pivot, 0.0f});
        }
    }
    // A turned car: its shape's front to the train's rear.
    const glm::mat4 flip = car.flipped ? glm::rotate(glm::mat4{1.0f}, pi, glm::vec3{0.0f, 1.0f, 0.0f}) : glm::mat4{1.0f};
    auto transform = glm::mat4{1.0f};
    if (state.derail != simulation::DerailKind::none && state.tilt != 0.0f) {
        // Overturning about the rail on the side it falls to: the roll
        // turns the body towards the side the car turned to for a
        // positive tilt (see CarState::tilt).
        const glm::vec3 turning{std::cos(body_heading), 0.0f, -std::sin(body_heading)};
        const auto pivot = centre + turning * (state.tilt > 0.0f ? 0.75f : -0.75f);
        const auto along = glm::normalize(glm::vec3{axis.x, 0.0f, axis.z});
        // Ground contact (RTS 0x58A390, its body against the ground):
        // where the body lands lies lower than the rail (an embankment),
        // the car goes down onto it as it rolls.
        const auto landing = centre + turning * (state.tilt > 0.0f ? 2.5f : -2.5f);
        if (const auto ground = ground_height(landing)) {
            const float drop = std::clamp(*ground + 0.2f - pivot.y, -6.0f, 0.0f);
            transform = glm::translate(transform, glm::vec3{0.0f, drop * (std::min)(1.0f, std::abs(state.tilt) / 1.2f), 0.0f});
        }
        transform = glm::translate(transform, pivot);
        transform = glm::rotate(transform, -state.tilt, along);
        transform = glm::translate(transform, -pivot);
    }
    transform = glm::translate(transform, centre);
    transform = glm::rotate(transform, body_heading, glm::vec3{0.0f, 1.0f, 0.0f});
    transform = glm::rotate(transform, -up, glm::vec3{1.0f, 0.0f, 0.0f});
    transform = glm::rotate(transform, -state.cant, glm::vec3{0.0f, 0.0f, 1.0f});
    transform = transform * motion * flip;
    return BodyPose{.transform = transform, .here = here, .heading = body_heading, .motion = glm::inverse(flip) * motion * flip};
}

void TrainView::list_consists() {
    consists_listed_ = true;
    std::function<void(const core::VirtualPath&)> walk = [&](const core::VirtualPath& directory) {
        for (const auto& entry : vfs_->list(directory)) {
            if (entry.directory) {
                walk(entry.path);
                continue;
            }
            const auto name = lower(std::string(entry.path.filename()));
            if (name.size() > 4 && name.ends_with(".con")) consists_.push_back(entry.path.str());
        }
    };
    for (const auto* folder : {"TRAINS/CONSISTS_RTS", "TRAINS/CONSISTS"}) {
        if (const auto path = core::VirtualPath::parse(folder)) walk(*path);
    }
    std::sort(consists_.begin(), consists_.end(), [](const std::string& a, const std::string& b) {
        return lower(a.substr(a.find_last_of('/') + 1)) < lower(b.substr(b.find_last_of('/') + 1));
    });
}

void TrainView::draw_cab_controls() {
#ifdef OPENRTS_HAS_IMGUI
    if (!cab_) return;
    bool on = engineer_.active();
    if (ImGui::Checkbox(tr("3D cab view"), &on)) set_engineer(on);
    if (on && !cab_->bound()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("(loading the cab)"));
    } else if (on) {
        ImGui::SameLine();
        ImGui::TextDisabled(tr("(%zu controls in the shape)"), cab_->switches_bound());
    }
    if (on) {
        ImGui::TextDisabled("%s", tr("Arrows: walk (Shift: run), Enter: stand up / sit down / a door, "
                                     "Ctrl+Enter: steps, ladders, through a door, RMB: look round, Alt: captions of the controls"));
        if (key_layout() == KeyLayout::openrts)
            ImGui::TextDisabled("%s", tr("On foot E: as Enter, Shift+E: as Ctrl+Enter; with nothing at hand E opens the car menu (seated E is the cab's)"));
        ImGui::TextDisabled("%s", trf("Mouse: a click works a switch, the wheel turns it a step; %s: the window, %s: head out",
                                      window_key_name(), head_out_key_name()).c_str());
        ImGui::Checkbox(tr("On foot outside: collide with objects (off: only the ground and trains)"), &walk_objects_);
        ImGui::Checkbox(tr("Through an open passage door: the next car's salon or cab"), &neighbour_rooms_);
        ImGui::Checkbox(tr("And through a shut one (its glass)"), &neighbour_rooms_shut_);
        // The paces (config.ini engineer.velocity / engineer.velocity1, as RTS), for this session.
        float walk = engineer_.walk_speed(), run = engineer_.run_speed();
        ImGui::SetNextItemWidth(160.0f);
        bool changed = ImGui::SliderFloat(tr("Walk, m/s"), &walk, 0.5f, 10.0f, "%.1f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        changed |= ImGui::SliderFloat(tr("With Shift, m/s"), &run, 1.0f, 150.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
        if (changed) engineer_.set_speeds(walk, run);
        ImGui::TextDisabled("%s", tr("End: slower, Shift+End: twice the Shift pace. From config.ini (engineer.velocity, engineer.velocity1)."));
    }
#endif
}

void TrainView::draw_overlay() {
#ifdef OPENRTS_HAS_IMGUI
    if (legacy_ && panels_shown()) legacy_->draw_window([this] { draw_cab_controls(); });
    draw_shell_asks();
    draw_savpe_maker();
    draw_savpe_window();
    // A few seconds' note (the walking collision switched, a meeting, what
    // say() tells), wrapped within 80 % of the view.
    if (ImGui::GetTime() < screen_note_until_ && !screen_note_.empty()) {
        const auto size = ImGui::GetIO().DisplaySize;
        const auto box = hud::hint_size(screen_note_, 12.0f, 6.0f);
        const ImVec2 corner{(size.x - box.x) * 0.5f, size.y * 0.72f};
        hud::hint(ImGui::GetForegroundDrawList(), corner, screen_note_, hud::text_colour, 10.0f, 12.0f, 6.0f);
    }
    // In a cab that does not drive the train: said all the while he is in
    // it (testers 2026-12-21: the change's message came once and went
    // unread; the cab's valve, lights and УПУ then do nothing).
    const auto note = cab_not_driving();
    if (note != cab_not_driving_logged_) {
        if (!note.empty()) std::cout << note << std::endl;
        cab_not_driving_logged_ = note;
    }
    if (!note.empty() && car_view_ == CarView::off) {
        const auto view = ui::game_view();
        const float wrap = (std::max)(view.size.x * 0.8f, 200.0f);
        const auto text_size = ImGui::CalcTextSize(note.c_str(), nullptr, false, wrap);
        const ImVec2 corner = view.offset((view.size.x - text_size.x) * 0.5f, view.size.y * 0.64f - text_size.y);
        auto* list = ui::game_foreground();
        list->AddRectFilled({corner.x - 8.0f, corner.y - 4.0f}, {corner.x + text_size.x + 8.0f, corner.y + text_size.y + 4.0f},
                            0xc0000000u, 4.0f);
        list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), corner, 0xff40c0ffu, note.c_str(), nullptr, wrap);
    }
    // What Enter does where the engineer stands (unless the hints are off).
    if (key_hints() && engineer_.active() && car_view_ == CarView::off && (!board_prompt_.empty() || !engineer_.prompt().empty())) {
        // Its keys as pressed (on foot in openRTS's keys E and Shift+E).
        const auto shown = engineer_keys(!board_prompt_.empty() ? board_prompt_ : engineer_.prompt(), engineer_.on_foot());
        const auto size = ImGui::GetIO().DisplaySize;
        const auto box = hud::hint_size(shown, 12.0f, 6.0f);
        const ImVec2 corner{(size.x - box.x) * 0.5f, size.y * 0.78f};
        hud::hint(ImGui::GetForegroundDrawList(), corner, shown, hud::text_colour, 10.0f, 12.0f, 6.0f);
    }
#endif
}

// A locomotive DLL asked to open a link or a program (its ShellExecute;
// the DLL host opens nothing, 2026-11-30): opened when it is on the
// player's list ("dll_links", one per line in viewer_state), else asked
// once: open it once, always, or not.
namespace {
std::vector<std::string> shell_allowed() {
    std::vector<std::string> out;
    const auto text = remembered("dll_links").value_or("");
    std::size_t at = 0;
    while (at < text.size()) {
        const auto end = text.find(' ', at);
        auto item = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() : end + 1;
        if (!item.empty()) out.push_back(std::move(item));
    }
    return out;
}

} // namespace

void shell_open(const std::string& what); // shell_open.cpp

void TrainView::take_shell_asks() {
    std::vector<std::string> asked;
    if (legacy_) for (auto& a : legacy_->take_shell_asked()) asked.push_back(std::move(a));
    if (helper_cab_) for (auto& a : helper_cab_->take_shell_asked()) asked.push_back(std::move(a));
    if (asked.empty()) return;
    const auto allowed = shell_allowed();
    for (auto& what : asked) {
        std::cout << trf("locomotive DLLs: asked to open %s", what.c_str()) << std::endl;
        if (std::find(allowed.begin(), allowed.end(), what) != allowed.end()) {
            shell_open(what);
        } else if (std::find(shell_asks_.begin(), shell_asks_.end(), what) == shell_asks_.end() &&
                   std::find(shell_refused_.begin(), shell_refused_.end(), what) == shell_refused_.end()) {
            shell_asks_.push_back(std::move(what));
        }
    }
}

void TrainView::draw_shell_asks() {
#ifdef OPENRTS_HAS_IMGUI
    take_shell_asks();
    if (shell_asks_.empty()) return;
    ImGui::SetNextWindowPos(ui::game_view().at(0.5f, 0.3f), ImGuiCond_Appearing, {0.5f, 0.0f});
    ui::keep_in_game_view("###dll_shell"); // in the map editor: inside the game's picture
    if (ImGui::Begin(tr("A locomotive's DLL wants to open###dll_shell"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        const auto what = shell_asks_.front();
        ImGui::TextUnformatted(what.c_str());
        if (ImGui::Button(tr("Open it once"))) {
            shell_open(what);
            shell_asks_.erase(shell_asks_.begin());
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("Always open it"))) {
            auto text = remembered("dll_links").value_or("");
            remember("dll_links", text + (text.empty() ? "" : " ") + what);
            shell_open(what);
            shell_asks_.erase(shell_asks_.begin());
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("Do not open it"))) {
            shell_refused_.push_back(what);
            shell_asks_.erase(shell_asks_.begin());
        }
        ImGui::TextDisabled("%s", tr("\"Always\" puts it on your list; nothing else a DLL asks is opened without asking."));
    }
    ImGui::End();
#endif
}

void TrainView::draw_panel() {
#ifdef OPENRTS_HAS_IMGUI
    // The buttons and switches first.
    // The network's own trains: walk to a cab door, or as a reserve "Drive".
    if (!boardable_.empty()) {
        ImGui::TextUnformatted(tr("Your trains (network): on foot, Enter at a cab door takes one"));
        for (const auto& unit : units_) {
            const auto id = unit.train->id();
            if (!boardable_.contains(id)) continue;
            ImGui::PushID(static_cast<int>(id));
            ImGui::BulletText("%s", unit.name.c_str());
            ImGui::SameLine();
            if (is_player(id)) {
                ImGui::TextDisabled("(%s)", tr("driven"));
            } else if (ImGui::SmallButton(tr("Drive"))) {
                if (const auto problem = board(id); !problem.empty()) message_ = tr(problem.c_str());
            }
            ImGui::PopID();
        }
    }
    draw_cab_controls();
    if (legacy_) {
        // With the free camera a choice (they take its WASD); on foot always on.
        bool keys = legacy_->keyboard();
        ImGui::BeginDisabled(legacy_->on_foot());
        if (ImGui::Checkbox(tr("Cab keys of the locomotive DLL (on foot always on)"), &keys)) legacy_->set_keyboard(keys);
        ImGui::EndDisabled();
    } else if (!legacy_status_.empty()) {
        ImGui::TextWrapped("%s %s", tr("Locomotive DLLs do not run:"), legacy_status_.c_str());
    }

    // Paths, consists and situations put and replace trains here: not in a
    // network game, where the server and its dispatchers own them.
    if (!network_game_) {
        if (!paths_.empty()) {
            path_choice_ = std::clamp(path_choice_, 0, static_cast<int>(paths_.size()) - 1);
            const auto label = [](const formats::TrainPath& path) {
                return path.file + (path.name.empty() ? "" : ": " + path.name);
            };
            if (ImGui::BeginCombo(tr("Path"), label(paths_[static_cast<std::size_t>(path_choice_)]).c_str())) {
                for (int i = 0; i < static_cast<int>(paths_.size()); ++i) {
                    if (ImGui::Selectable(label(paths_[static_cast<std::size_t>(i)]).c_str(), i == path_choice_)) path_choice_ = i;
                }
                ImGui::EndCombo();
            }
            if (loaded() && ImGui::Button(tr("Put on the path start"))) pending_path_ = true;
        } else {
            ImGui::TextDisabled(tr("The route has no paths (PATHS/*.pat)."));
        }
        if (ImGui::TreeNode(tr("Consist"))) {
            if (!consists_listed_) list_consists();
            ImGui::InputText(tr("Filter"), filter_, sizeof(filter_));
            const auto filter = lower(filter_);
            if (ImGui::BeginListBox("##consists", ImVec2(-1.0f, 160.0f))) {
                int shown = 0;
                for (int i = 0; i < static_cast<int>(consists_.size()) && shown < 300; ++i) {
                    const auto& path = consists_[static_cast<std::size_t>(i)];
                    const auto name = path.substr(path.find_last_of('/') + 1);
                    if (!filter.empty() && lower(name).find(filter) == std::string::npos) continue;
                    ++shown;
                    // The same file name in two folders: each its own item, the folder said.
                    const bool twin = (i > 0 && consists_[static_cast<std::size_t>(i - 1)].ends_with("/" + name)) ||
                                      (i + 1 < static_cast<int>(consists_.size()) && consists_[static_cast<std::size_t>(i + 1)].ends_with("/" + name));
                    const auto label = twin ? name + "  (" + path.substr(0, path.find_last_of('/')) + ")" : name;
                    ImGui::PushID(i);
                    if (ImGui::Selectable(label.c_str(), i == consist_choice_)) consist_choice_ = i;
                    ImGui::PopID();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", path.c_str());
                }
                ImGui::EndListBox();
            }
            // The DLLs' start: cold (everything off), on (standing ready), running.
            int start = start_state_ == 0 ? 1 : start_state_ == 1 ? 2 : 0;
            const char* starts[] = {tr("running"), tr("cold"), tr("on, standing")};
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::Combo(tr("Start state##consist"), &start, starts, 3)) start_state_ = start == 1 ? 0 : start == 2 ? 1 : -1;
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("(at the next load)"));
            if (consist_choice_ >= 0 && consist_choice_ < static_cast<int>(consists_.size()) && ImGui::Button(tr("Load on the path"))) {
                pending_load_ = consists_[static_cast<std::size_t>(consist_choice_)];
            }
            ImGui::TreePop();
        }
        // The trains as they stand: saved, and put back (here or from the start menu).
        if (ImGui::TreeNode(tr("Situations##train_situations"))) {
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputTextWithHint("##situation_name", tr("name"), situation_name_.data(), situation_name_.size());
            ImGui::SameLine();
            if (ImGui::Button(tr("Save the trains"))) {
                const std::string name(situation_name_.data());
                const auto error = save_situation(name);
                message_ = error.empty() ? trf("situation %s saved", name.c_str()) : error;
            }
            const auto saved = situations();
            if (saved.empty()) {
                ImGui::TextDisabled("%s", tr("No saved situations on this route yet."));
            } else {
                situation_choice_ = std::clamp(situation_choice_, 0, static_cast<int>(saved.size()) - 1);
                if (ImGui::BeginListBox("##situations", ImVec2(-1.0f, 110.0f))) {
                    for (int i = 0; i < static_cast<int>(saved.size()); ++i) {
                        if (ImGui::Selectable(saved[static_cast<std::size_t>(i)].c_str(), i == situation_choice_)) situation_choice_ = i;
                    }
                    ImGui::EndListBox();
                }
                const auto& chosen = saved[static_cast<std::size_t>(situation_choice_)];
                const auto file = situation_folder() / std::filesystem::path(std::u8string(chosen.begin(), chosen.end())).replace_extension(".situation");
                if (ImGui::Button(tr("Put the trains back"))) request_situation(file);
                ImGui::SameLine();
                if (ImGui::Button(tr("Delete"))) {
                    std::error_code fs_error;
                    std::filesystem::remove(file, fs_error);
                    message_ = trf("situation %s deleted", chosen.c_str());
                }
            }
            ImGui::TreePop();
        }
        draw_placements();
    }
    if (!message_.empty()) ImGui::TextUnformatted(message_.c_str());
    const bool own = loaded() && !units_.front().remote;
    if (own && placed()) {
        const auto& train = driven();
        const auto driven = driven_car();
        const bool dll_driven = driven != SIZE_MAX && dll_car(0, driven);
        // A section each (testers 2026-11-22: the settings ran together):
        // the camera and the body, the brakes, the line, the cars.
        ImGui::SeparatorText(tr("Camera and body"));
        ImGui::Checkbox(tr("Camera follows (V)"), &follow_);
        if (ImGui::SliderFloat(tr("Body sway"), &sway_scale_, 0.0f, 10.0f, "%.1f")) {
            char text[16];
            std::snprintf(text, sizeof text, "%.2f", sway_scale_);
            remember("body_sway", text);
        }
        // The size of the swing of whichever model is chosen (testers
        // 2026-11-21: "1 = RTS" read as "other values: openRTS's").
        ImGui::TextDisabled("%s", trf("1: as the \"%s\" model sways, 0: none",
                                      train.settings().body_motion == simulation::BodyMotionModel::rts ? "RTS" : "openRTS")
                                      .c_str());
        if (ImGui::Checkbox(tr("Speed limits without the route's +3 km/h"), &limits_without_tolerance_)) {
            remember("limits_without_tolerance", limits_without_tolerance_ ? "1" : "0");
            limits_->set_without_tolerance(limits_without_tolerance_);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr(limits_without_tolerance_
                                         ? "(103 is 100, 83 is 80, 28 is 25: the order's limit, as a real КЛУБ-У's map has it; for the monitor, F5, the drivers and the DLLs. MaDaDev's КЛУБ then blinks from 3 km/h below the limit, sounds from 2 below and whistles over it: the route's +3 hid that)"
                                         : "(as the route gives them: many give 3 km/h over the order's, 103 for 100)"));
        ImGui::Checkbox(tr("Car loops start at random points"), &random_loop_phase_);
        ImGui::SameLine();
        ImGui::TextDisabled(tr("(openRTS: identical loops on many cars do not add up in phase; RTS starts them together)"));
        if (ImGui::SliderInt(tr("Coupler sub-steps"), &substeps_, 1, 4)) {
            for (auto& unit : units_) unit.train->set_coupler_substeps(static_cast<std::uint32_t>(substeps_));
        }
        ImGui::SameLine();
        ImGui::TextDisabled(substeps_ == 1 ? "(RTS)" : "(experimental)");
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("(flow along the pipe, 483 / 292 / 305 distributors, 280 m/s emergency wave, the shoes' friction by speed)"));
        if (!gauges_air_loaded_) {
            gauges_air_loaded_ = true;
            gauges_air_ = remembered("gauges_openrts_air").value_or("1") == "1";
        }
        {
            // One choice for the brakes' settings below (BrakeSet); changed one
            // by one they are the player's own, kept for when chosen again.
            const auto now = brake_set();
            const int preset = now == rts_brakes ? 0 : now == real_brakes ? 1 : 2;
            if (brake_custom_code_.empty()) brake_custom_code_ = remembered("brakes_custom").value_or("");
            if (preset == 2) {
                const auto code = brake_set_code(now);
                if (code != brake_custom_code_) {
                    brake_custom_code_ = code;
                    remember("brakes_custom", code);
                }
            }
            const char* presets[] = {tr("as RTS"), tr("realistic (openRTS)"), tr("my own")};
            int chosen = preset;
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo(tr("Brakes##preset"), &chosen, presets, 3) && chosen != preset) {
                if (chosen == 0) {
                    apply_brake_set(rts_brakes);
                } else if (chosen == 1) {
                    apply_brake_set(real_brakes);
                } else if (const auto saved = brake_set_from(brake_custom_code_)) {
                    apply_brake_set(*saved);
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr(preset == 0   ? "(RTS's air and adhesion, the DLLs' gauges)"
                                         : preset == 1 ? "(openRTS's air, its valve over Brakes.dll, rails by the weather, real brake forces)"
                                                       : "(your own: the settings below as you set them)"));
        }
        if (ImGui::Checkbox(tr("Resistance by the ПТР"), &ptr_resistance_)) {
            remember("ptr_resistance", ptr_resistance_ ? "1" : "0");
            for (auto& unit : units_)
                unit.train->set_resistance_model(ptr_resistance_ ? simulation::ResistanceModel::ptr
                                                                 : simulation::ResistanceModel::msts);
        }
        ImGui::SameLine();
        ImGui::TextDisabled(tr("(w0 = b0 + (b1 + b2 V + b3 V^2) / q; off: the car's Friction)"));
        if (ImGui::Checkbox(tr("Wheelsets slip"), &axle_dynamics_)) {
            remember("axle_dynamics", axle_dynamics_ ? "1" : "0");
            for (auto& unit : units_) unit.train->set_axle_dynamics(axle_dynamics_);
        }
        ImGui::SameLine();
        ImGui::TextDisabled(tr("(every axle pulls at the creep its own turning allows)"));
        {
            // Trains with locomotive DLLs under the realistic air (docs/train.md).
            const char* modes[] = {tr("RTS air (their valves are made for it)"), tr("the DLL's valve, its УР into the realistic air"),
                                   tr("openRTS valve over Brakes.dll (experimental)")};
            ImGui::SetNextItemWidth(330.0f);
            if (ImGui::Combo(tr("Trains with DLLs##dll_air"), &dll_air_, modes, 3)) {
                dll_air_loaded_ = true;
                remember("dll_air", std::to_string(dll_air_));
                if (legacy_) legacy_->set_air(static_cast<trainplugin::DllAir>(dll_air_));
            }
            ImGui::TextDisabled("%s", tr(dll_air_ == 0 ? "(as RTS: the DLL works the train's pipe and triple valves)"
                                                 : dll_air_ == 1 ? "(the DLL keeps its valve, gauges and protections; the pipe follows its УР, its ЭПК vents it)"
                                                                 : "(the cab's 395 handle (BR_395ID1) works openRTS's valve; the УР gauge shows it; Brakes.dll's ЭПК, КЛУБ and ЭПТ stay)"));
            // Brakes.dll's brakes or openRTS's devices in their place
            // (docs/brakes-dll-replacement.md), and whose numbers.
            const bool can_own = realistic_air_ && dll_air_ != 0;
            ImGui::BeginDisabled(!can_own);
            const char* owners[] = {tr("Brakes.dll"), tr("openRTS (experimental)")};
            ImGui::SetNextItemWidth(330.0f);
            if (ImGui::Combo(tr("Brakes##own_brakes"), &own_brakes_, owners, 2)) {
                own_brakes_loaded_ = true;
                remember("own_brakes", std::to_string(own_brakes_));
            }
            const char* numbers[] = {tr("as Brakes.dll"), tr("openRTS (from the books)")};
            ImGui::SetNextItemWidth(330.0f);
            if (ImGui::Combo(tr("Brake numbers##brake_numbers"), &brake_numbers_, numbers, 2)) {
                own_brakes_loaded_ = true;
                remember("brake_numbers", std::to_string(brake_numbers_));
            }
            ImGui::SetNextItemWidth(330.0f);
            if (ImGui::Combo(tr("КЛУБ##own_klub"), &own_klub_, owners, 2)) {
                own_brakes_loaded_ = true;
                remember("own_klub", std::to_string(own_klub_));
            }
            ImGui::EndDisabled();
            if (legacy_) legacy_->set_own_klub(own_klub_ == 1);
            if (legacy_) legacy_->set_own_brakes(own_brakes_ == 1, brake_numbers_ == 1);
            ImGui::TextDisabled("%s", tr(!can_own ? "(works with the realistic air on and Trains with DLLs not as RTS)"
                                         : own_brakes_ == 0 ? "(MaDaDev's Brakes.dll works the 395, the 254, the cocks and the ЭПТ)"
                                         : brake_numbers_ == 0 ? "(openRTS's 395, 254, cocks and ЭПТ with Brakes.dll's numbers; Brakes.dll keeps the КЛУБ, the ЭПК and the sounds)"
                                                               : "(openRTS's 395, 254, cocks and ЭПТ with the books' numbers; Brakes.dll keeps the КЛУБ, the ЭПК and the sounds)"));
            ImGui::TextDisabled("%s", tr(!can_own ? "(works with the realistic air on and Trains with DLLs not as RTS)"
                                         : own_klub_ == 0 ? "(MaDaDev's Brakes.dll's КЛУБ-У)"
                                                          : "(openRTS's КЛУБ-У as Brakes.dll's: the ЭПК, the screen, the lamps; switched on, the track and the train's data are entered again)"));
            if (can_own && own_klub_ == 1 && legacy_)
                ImGui::TextUnformatted(legacy_->klub_cars() ? tr("This train's КЛУБ is openRTS's.")
                                                            : tr("This train keeps Brakes.dll's КЛУБ (none, or a locomotive with two cabs)."));
            ImGui::BeginDisabled(!can_own || own_klub_ != 1 || own_brakes_ != 1);
            if (ImGui::Checkbox(tr("Without Brakes.dll where all of it is openRTS's (from the next train)"), &no_brakes_dll_))
                remember("no_brakes_dll", no_brakes_dll_ ? "1" : "0");
            ImGui::EndDisabled();
            ImGui::TextDisabled("%s", tr("(a КЛУБ's locomotive on openRTS's brakes, no speed recorder: Brakes.dll is not loaded on it, openRTS's devices do all; to go back, load the train again with it off)"));
            if (legacy_ && legacy_->without_brakes_dll())
                ImGui::Text(tr("Brakes.dll is not loaded on %d cars of this train."), static_cast<int>(legacy_->without_brakes_dll()));
            if (can_own && own_klub_ == 1) {
                if (ImGui::Checkbox(tr("КЛУБ: platforms, crossings and limits in the next object line"), &klub_objects_))
                    remember("klub_objects", klub_objects_ ? "1" : "0");
                ImGui::TextDisabled("%s", klub_objects_ ? tr("(as Brakes.dll's: one within 500 m in place of the target signal)")
                                                        : tr("(off: the line always shows the target signal and its distance)"));
                if (ImGui::Checkbox(tr("Electronic map (ЭК) from the route database"), &klub_map_)) remember("klub_map", klub_map_ ? "1" : "0");
                const auto* map = klub_map_ ? electronic_map() : nullptr;
                ImGui::TextDisabled("%s", !klub_map_ ? tr("(off: a track entered only turns the ЭК on, the target the next signal as the switches stand, as Brakes.dll's)")
                                          : !map      ? tr("(the map is being made)")
                                          : map->empty()
                                              ? tr("(the route database has no station tracks: as Brakes.dll's, the next signal as the switches stand)")
                                              : trf("(%zu station tracks: the target the entered track's signal whatever way the switches lie; a number the map has not: \"без ЭК\")",
                                                    map->tracks().size()).c_str());
            }
            // The player's locomotive: openRTS's devices, or why it keeps Brakes.dll.
            if (can_own && own_brakes_ == 1 && !units_.empty()) {
                const auto& player_train = *units_.front().train;
                const auto player_car = driven_car();
                if (player_car != SIZE_MAX && player_car < player_train.cars().size() && player_train.cars()[player_car].definition &&
                    player_train.cars()[player_car].definition->engine) {
                    const auto& parameters = brakes_parameters_of(*player_train.cars()[player_car].definition->engine);
                    if (!parameters.present) {
                        ImGui::TextUnformatted(tr("This locomotive has no Brakes.dll."));
                    } else if (!parameters.understood()) {
                        ImGui::Text(tr("This locomotive keeps Brakes.dll: openRTS does not know its %s."), parameters.unknown.c_str());
                    } else {
                        ImGui::TextUnformatted(tr("This locomotive's brakes are openRTS's."));
                    }
                }
            }
            // The cab's gauges of the pipe, the cylinders and the main
            // reservoir from the model's air (CabView::AirGauges).
            if (ImGui::Checkbox(tr("Cab gauges show openRTS's air (pipe, cylinders, main reservoir)"), &gauges_air_))
                remember("gauges_openrts_air", gauges_air_ ? "1" : "0");
            ImGui::TextDisabled("%s", tr(gauges_air_ ? "(the gauges named DTM, DTC1, DTC2, DGR show what F5 shows; the others stay the DLL's)"
                                                     : "(as the DLL draws them: its own needles, which may lag or run ahead of F5)"));
        }
        {
            // The rails' adhesion (adhesion.hpp): traction and, with the realistic
            // air, wheel slide and the shoes' wetness and warmth.
            const char* rails[] = {tr("as RTS (no weather)"), tr("by the weather"), tr("dry"), tr("wet"), tr("snow"), tr("ice"), tr("leaves")};
            ImGui::SetNextItemWidth(200.0f);
            if (ImGui::Combo(tr("Rails##rails"), &rails_, rails, 7)) {
                rails_loaded_ = true;
                remember("rails", std::to_string(rails_));
            }
            ImGui::SameLine();
            const auto now = rails_now();
            ImGui::TextDisabled("%s", tr(now == simulation::RailCondition::rts    ? "(RTS's adhesion; no wheel slide limit by weather)"
                                         : now == simulation::RailCondition::dry  ? "(now dry: adhesion 0.33 standing, 0.21 at 100 km/h)"
                                         : now == simulation::RailCondition::wet  ? "(now wet: 0.65 of dry; the shoes get wet, braking dries them)"
                                         : now == simulation::RailCondition::snow ? "(now snow: 0.5 of dry; the shoes get wet, braking dries them)"
                                         : now == simulation::RailCondition::ice  ? "(now ice: 0.35 of dry)"
                                                                                  : "(now leaves: 0.3 of dry)"));
        }
        if (ImGui::Checkbox(tr("Limit the brake force to real stock's (openRTS)"), &limit_brake_force_)) {
            rails_loaded_ = true;
            remember("limit_brake_force", limit_brake_force_ ? "1" : "0");
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr(limit_brake_force_
                                         ? "(with the realistic air: at most what real stock with its shoes gives; some content brakes 3x harder and slides on dry rails)"
                                         : "(off: the brake force as the stock's files give it)"));
        {
            // The brakes' condition and pressing (realistic air; docs/train.md
            // "Brake condition", testers' proposal 2026-11-17).
            ImGui::BeginDisabled(!realistic_air_);
            std::array<std::string, 11> names;
            names[0] = tr("off: as the files give it");
            for (int c = 1; c <= 10; ++c) names[static_cast<std::size_t>(c)] = std::to_string(c);
            names[1] = tr("1: due for an overhaul");
            names[6] = tr("6: in service");
            names[10] = tr("10: from the works");
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::BeginCombo(tr("Brake condition##condition"), names[static_cast<std::size_t>(brake_condition_)].c_str())) {
                for (int c = 0; c <= 10; ++c) {
                    if (ImGui::Selectable(names[static_cast<std::size_t>(c)].c_str(), c == brake_condition_)) {
                        brake_condition_ = c;
                        remember("brake_condition", std::to_string(c));
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr(!realistic_air_ ? "(works with the realistic air on)"
                                         : brake_condition_ == 0
                                             ? "(every car as its files give it: no leaks of its own, its distributor as the book's)"
                                             : "(the worse, the more the pipe, cylinders and main reservoir leak, the slower and less alike the distributors, the weaker the rigging; even at 10 the cars differ a little)"));
            // What the driven train has now.
            if (realistic_air_ && brake_condition_ != 0 && !units_.empty() && units_.front().train) {
                const auto& cars = units_.front().train->cars();
                float leak = 0.0f, slow = 9.0f, fast = 0.0f, weak = 9.0f, strong = 0.0f;
                for (const auto& car : cars) {
                    leak += car.wear.pipe_leak;
                    slow = (std::min)(slow, car.wear.pace);
                    fast = (std::max)(fast, car.wear.pace);
                    weak = (std::min)(weak, car.wear.rigging);
                    strong = (std::max)(strong, car.wear.rigging);
                }
                if (!cars.empty())
                    ImGui::TextDisabled(tr("(this train: the pipe leaks %.2f atm/min by itself, the distributors' pace %.0f-%.0f %%, the rigging %.0f-%.0f %%)"),
                                        leak / static_cast<float>(cars.size()), slow * 100.0f, fast * 100.0f, weak * 100.0f, strong * 100.0f);
            }
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::SliderInt(tr("Brake pressing##pressing"), &brake_pressing_, 50, 150, "%d %%")) remember("brake_pressing", std::to_string(brake_pressing_));
            ImGui::SameLine();
            if (realistic_air_ && !units_.empty() && units_.front().train)
                ImGui::TextDisabled(tr("(the shoes' force of every car; the driven train now %.0f tf per 100 tf of weight, as cast-iron shoes)"),
                                    units_.front().train->brake_pressing());
            else
                ImGui::TextDisabled("%s", tr("(the shoes' force of every car, as a factor; works with the realistic air on)"));
            ImGui::EndDisabled();
        }
        if (ImGui::Checkbox(tr("Distributor stability in the RTS model (openRTS)"), &distributor_stability_)) {
            distributor_stability_loaded_ = true;
            remember("distributor_stability", distributor_stability_ ? "1" : "0");
            for (auto& unit : units_) unit.train->set_distributor_stability(distributor_stability_);
        }
        // openRTS's САВПЭ's timetable (docs/savpe.md, stage 4): made here, taken at once.
        if (savpe_) {
            ImGui::SeparatorText("САВПЭ");
            if (savpe_timetable_)
                ImGui::TextWrapped("%s", trf("Goes by the timetable of train %u (made on the path %s).", savpe_timetable_->number,
                                             savpe_timetable_->path.c_str()).c_str());
            else
                ImGui::TextWrapped("%s", tr("No timetable: every stop of the path is announced, the screen shows no times."));
            // Its voices: where they come from, the stops without one (docs/savpe.md, "Own voices").
            if (!savpe_->voices_text().empty()) ImGui::TextWrapped("%s", savpe_->voices_text().c_str());
            ImGui::TextWrapped("%s", tr("A timetable keeps the times alone; the voices are found for the stops by their names and places."));
            if (savpe_panel_ && !savpe_panel_->powered())
                ImGui::TextWrapped("%s", tr("The САВПЭ is switched off (its «Сеть» in the cab): it says nothing and shows nothing."));
            else if (savpe_panel_ && !savpe_->device().started())
                ImGui::TextWrapped("%s", tr("The САВПЭ waits for ПУСК: the first ПУСК gives the welcome; then ТЕСТ takes the pause (the star) off, "
                                            "the next stop comes 15 s before the departure."));
            // The timetable while driving (also Ctrl+F11).
            if (ImGui::Button(savpe_window_.is_open() ? tr("Hide the САВПЭ timetable (Ctrl+F11)") : tr("Show the САВПЭ timetable (Ctrl+F11)")))
                toggle_savpe_timetable();
            if (network_game_)
                ImGui::TextWrapped("%s", tr("A САВПЭ timetable is made in single player; here it is taken by the train's number."));
            else if (ImGui::Button(tr("Make a САВПЭ timetable...")))
                open_savpe_maker();
        }
        draw_end_cock_test(train, driven);
        if (line_engines_) {
            ImGui::SeparatorText(tr("Overhead line"));
            ImGui::Checkbox(tr("pantographs can burn the wire"), &electrification_->wire_burning);
        }
        ImGui::SeparatorText(tr("Cars and coupling"));
        if (ImGui::TreeNode(tr("Car list and uncoupling"))) {
            // Uncoupling as from the RTS menu: both end cocks closed, the
            // couplers left open so the parts do not couple again by themselves.
            const auto& cars = units_.front().cars;
            for (std::size_t i = 0; i < cars.size(); ++i) {
                const auto& state = train.cars()[i];
                ImGui::Text("%2zu %s%s%s", i + 1, cars[i].definition ? cars[i].definition->name.c_str() : "?",
                            state.flipped ? tr(" (turned)") : "", state.derailed ? tr(" DERAILED") : "");
                if (i + 1 < cars.size()) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::SmallButton(tr("uncouple here"))) pending_uncouple_ = i + 1;
                    ImGui::PopID();
                }
            }
            if (units_.size() > 1) {
                ImGui::Separator();
                for (std::size_t u = 1; u < units_.size(); ++u) {
                    const auto& cut = *units_[u].train;
                    ImGui::Text(tr("Cut %zu: %zu cars, %.1f km/h, pipe %.2f atm%s"), u, cut.cars().size(), cut.speed() * 3.6,
                                cut.cars().empty() ? 0.0f : cut.cars().front().pipe, cut.derailed() ? ", derailed" : "");
                }
                ImGui::TextDisabled(tr("Push gently into a cut with automatic couplers to couple; open couplers only push."));
            }
            ImGui::TreePop();
        }
        // For developers (F12): what tests the simulation rather than plays it.
        if (developer_mode()) {
            ImGui::SeparatorText(tr("For developers"));
            if (ImGui::Checkbox(tr("Speed limits without the route's +3 km/h"), &limits_without_tolerance_)) {
                remember("limits_without_tolerance", limits_without_tolerance_ ? "1" : "0");
                limits_->set_without_tolerance(limits_without_tolerance_);
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr(limits_without_tolerance_
                                             ? "(103 is 100, 83 is 80, 28 is 25: the order's limit, as a real КЛУБ-У's map has it; for the monitor, F5, the drivers and the DLLs. MaDaDev's КЛУБ then blinks from 3 km/h below the limit, sounds from 2 below and whistles over it: the route's +3 hid that)"
                                             : "(as the route gives them: many give 3 km/h over the order's, 103 for 100)"));
            ImGui::Checkbox(tr("Car loops start at random points"), &random_loop_phase_);
            ImGui::SameLine();
            ImGui::TextDisabled(tr("(openRTS: identical loops on many cars do not add up in phase; RTS starts them together)"));
            if (ImGui::SliderInt(tr("Coupler sub-steps"), &substeps_, 1, 4)) {
                for (auto& unit : units_) unit.train->set_coupler_substeps(static_cast<std::uint32_t>(substeps_));
            }
            ImGui::SameLine();
            ImGui::TextDisabled(substeps_ == 1 ? "(RTS)" : "(experimental)");
            if (line_engines_) {
                ImGui::Checkbox(tr("each engine its own voltage##line"), &electrification_->own_voltage);
                if (electrification_->mode() != simulation::Electrification::Mode::sections && !electrification_->own_voltage) {
                    ImGui::SameLine();
                    ImGui::TextDisabled(electrification_->mode() == simulation::Electrification::Mode::single_type
                                            ? tr("(the route's one supply type)")
                                        : electrification_->mode() == simulation::Electrification::Mode::by_engine
                                            ? tr("(no .electrotype: the engine's own voltage, as RTS)")
                                            : tr("(the route is not electrified)"));
                }
            }
#ifdef OPENRTS_HAS_RMLUI
            // The trains' displays read again for their authors (docs/train-displays.md).
            if (displays_) {
                if (ImGui::Button(tr("Read the train displays anew (documents, styles, scripts)"))) displays_->reload();
                bool watch = displays_->watching();
                if (ImGui::Checkbox(tr("Read the train displays anew when their files change"), &watch)) displays_->set_watch(watch);
                ImGui::TextDisabled(tr("Train displays: %zu alive, %zu drawn in the last frame"), displays_->alive(), displays_->drawn());
            }
#endif
        }
    }

    // What the train is doing.
    if (!loaded()) return;
    ImGui::SeparatorText(tr("The train now"));
    // The network: the player's train was taken away or taken off the
    // track and another client's is first now; nothing below is his.
    if (units_.front().remote) {
        if (helping_ && units_.front().train->id() == helping_) {
            const auto* name = units_.front().name.c_str();
            ImGui::TextWrapped("%s", helping_by_server_ ? trf("You drive %s: the server computes the train, its cab shows the server's state, your hands work it.", name).c_str()
                                     : helping_owner_   ? trf("%s is yours with others: its cab shows what the openRTS that runs it shows, your hands work it.", name).c_str()
                                                        : trf("You are the engineer's helper in %s: its cab shows what his DLLs show, your hands work it.", name).c_str());
            return;
        }
        ImGui::TextUnformatted(tr("You have no train: the free camera (the dispatcher assigns one)"));
        return;
    }
    const auto& train = driven();

    ImGui::Text(tr("%s: %zu cars, %.0f m, %.0f t"), units_.front().name.c_str(), units_.front().cars.size(), train.length(),
                train.mass() / 1000.0);
    if (!placed()) {
        ImGui::TextUnformatted(tr("Not on the track: put it with Track control (Ctrl+Alt+F7) or on a path start."));
        return;
    }
    // The readouts are for developers (F12); a player keeps the keys of a
    // train without a DLL and the plugin's name.
    if (!developer_mode()) {
        if (native_) ImGui::Text(tr("Native plugin: %s (the cab's keys and mouse)"), native_->plugin_name().c_str());
        if (driver_ && !legacy_ && !native_) {
            ImGui::TextUnformatted(tr("Home/End: throttle  PgUp/PgDn: reverser  ] [: brake valve V..I (hold [ in I)  , .: independent"));
            ImGui::TextUnformatted(tr("Horn Space, bell B, sander X, pantographs P, doors Y (left) and U (right)"));
        }
        return;
    }
    const auto& head = train.cars().front();
    double worst_coupler = 0.0;
    for (const auto& car : train.cars()) worst_coupler = (std::max)(worst_coupler, std::abs(static_cast<double>(car.coupler_force)));
    ImGui::Text(tr("Speed %.1f km/h, acceleration %.2f m/s2%s"), train.speed() * 3.6, head.acceleration,
                train.derailed() ? "  DERAILED" : "");
    const auto driven = driven_car();
    if (driven != SIZE_MAX && dll_car(0, driven)) {
        // A DLL's cab: its handles are the cab's; the УР is the valve's
        // working the pipe (the DLL's, or openRTS's over Brakes.dll).
        const auto ur = equalising_of(0, driven);
        const auto mode = legacy_ ? legacy_->air() : trainplugin::DllAir::rts;
        const auto* asked = train.demands_of(driven);
        const char* valve = asked && asked->cab_brakes ? tr("openRTS brakes")
                          : mode == trainplugin::DllAir::own_valve && train.cars()[driven].definition->engine->brakes_library.valve >= 0
                              ? tr("openRTS valve over Brakes.dll")
                              : tr("the DLL's valve");
        ImGui::TextUnformatted(tr("The locomotive DLL drives it: its handles are in the cab."));
        if (ur) {
            ImGui::Text(tr("Equalising reservoir %.2f atm (%s)"), *ur, valve);
        } else {
            ImGui::Text(tr("Equalising reservoir: its DLL does not give it (%s)"), valve);
        }
    } else if (driver_) {
        ImGui::Text(tr("Throttle %u/%u  reverser %s  brake %s  independent %.1f atm"), driver_->throttle, driver_->notches,
                    driver_->reverser > 0 ? tr("forward") : driver_->reverser < 0 ? tr("back") : tr("neutral"),
                    handle_name(driver_->brake), driver_->independent);
        ImGui::Text(tr("Equalising reservoir %.2f atm (II keeps %.1f)"), driver_->equalising, driver_->charging_pressure);
        if (driver_->ep_brake) ImGui::Text(tr("EP brake: demand %.2f atm (VE/V apply, III/IV hold, I/II release)"), driver_->ep_target);
    }
    ImGui::Text(tr("Pipe %.2f  cylinder %.2f  aux %.2f  main reservoir %.2f atm"), head.pipe, head.cylinder, head.auxiliary,
                head.main_reservoir);
    if (driver_ && !legacy_ && !native_) {
        // openRTS's default logic for a train without a DLL (its keys).
        ImGui::TextDisabled("%s", tr("Horn Space, bell B, sander X, pantographs P, doors Y (left) and U (right)"));
        std::string now;
        const auto add = [&](const char* what) { now += (now.empty() ? "" : ", ") + std::string(tr(what)); };
        if (horn_) add("horn");
        if (bell_) add("bell");
        if (driver_->sanding) add("sanding");
        if (pantographs_down_) add("pantographs lowered");
        if (doors_open_[1]) add("left doors open");
        if (doors_open_[0]) add("right doors open");
        if (!now.empty()) ImGui::TextUnformatted(now.c_str());
    }
    if (native_) ImGui::Text(tr("Native plugin: %s (the cab's keys and mouse)"), native_->plugin_name().c_str());
    if (line_engines_) {
        // Each electric engine's pantograph current and the wire's heat (RTS 0x503CE4).
        for (std::size_t i = 0; i < train.cars().size(); ++i) {
            const auto& c = train.cars()[i];
            if (!c.definition->engine || c.definition->engine->kind != formats::EngineKind::electric) continue;
            const auto& e = *c.definition->engine;
            const float limit = e.max_line_current * e.max_line_current_burn_time;
            if (c.line_burnt) {
                ImGui::Text(tr("Car %zu: the wire burnt, %.0f s to cool"), i + 1, (std::max)(60.0f - c.line_heat, 0.0f));
            } else if (limit > 0.0f) {
                ImGui::Text(tr("Car %zu: line current %.0f A, wire heat %.0f %%"), i + 1, c.line_current, c.line_heat / limit * 100.0f);
            } else {
                ImGui::Text(tr("Car %zu: line current %.0f A"), i + 1, c.line_current);
            }
        }
        if (line_.voltage <= 0.0f) {
            ImGui::TextUnformatted(tr("Overhead line: no voltage (pantographs down, no wire or a dead section)"));
        } else if (line_.frequency > 0.0f) {
            ImGui::Text(tr("Overhead line: %.1f kV AC %.0f Hz"), line_.voltage / 1000.0f, line_.frequency);
        } else {
            ImGui::Text(tr("Overhead line: %.2f kV DC"), line_.voltage / 1000.0f);
        }
    }
    const auto& last = train.cars().back();
    ImGui::Text(tr("Last car: pipe %.2f cylinder %.2f; worst coupler %.0f kN"), last.pipe, last.cylinder, worst_coupler / 1000.0);
    ImGui::Text(tr("Joints %zu, junctions %zu%s; coupler breaks %zu, derailments %zu"), joints_, junctions_,
                end_of_track_ ? ", END OF TRACK" : "", coupler_breaks_, derailments_);
    ImGui::TextUnformatted(tr("Home/End: throttle  PgUp/PgDn: reverser  ] [: brake valve V..I (hold [ in I)  , .: independent"));
#endif
}

} // namespace openrts::viewer
#endif
