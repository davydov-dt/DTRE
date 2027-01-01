// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/car_tree.hpp>

#include <openrts/assets/car_model.hpp>
#include <openrts/assets/mirror_faces.hpp>
#include <openrts/assets/model.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/core/core.hpp>
#include <openrts/editor/car_eye.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/ui/text.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;

namespace {

using Vec = std::array<float, 3>;

constexpr float standing_eye = 1.55f; // over the floor
constexpr float seated_eye = 0.81f; // the eye over the chair's place (RTS's engineer.Height1)

[[nodiscard]] glm::vec3 to_glm(const Vec& v) {
    return {v[0], v[1], v[2]};
}
[[nodiscard]] Vec from_glm(const glm::vec3& v) {
    return {v.x, v.y, v.z};
}

// A node's matrix: three basis rows, then the translation (row vectors).
[[nodiscard]] glm::mat4 matrix_of(const assets::NodeMatrix& node) {
    const auto* v = node.values;
    return {{v[0], v[1], v[2], 0.0f}, {v[3], v[4], v[5], 0.0f}, {v[6], v[7], v[8], 0.0f}, {v[9], v[10], v[11], 1.0f}};
}

// Without the spaces round it and a colon after it.
[[nodiscard]] std::string trimmed(std::string text) {
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n' || text.back() == ':')) text.pop_back();
    std::size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
    return text.substr(start);
}

// The same, and without the brackets a position's name stands in ("[ОП5]").
[[nodiscard]] std::string unbracketed(std::string text) {
    text = trimmed(std::move(text));
    if (text.size() > 2 && text.front() == '[' && text.find(']') == text.size() - 1) text = trimmed(text.substr(1, text.size() - 2));
    return text;
}

// The number a name ends with ("pantograph2a": 2; `letter`: an a or b after it), -1 none.
[[nodiscard]] int number_of(std::string_view name, const bool letter = false) {
    if (letter && !name.empty() && (name.back() == 'a' || name.back() == 'b')) name.remove_suffix(1);
    std::size_t start = name.size();
    while (start > 0 && name[start - 1] >= '0' && name[start - 1] <= '9') --start;
    if (start == name.size() || name.size() - start > 6) return -1;
    return std::atoi(std::string(name.substr(start)).c_str());
}

[[nodiscard]] std::string decimal(const float value, const char* format = "%.2f") {
    char text[48];
    std::snprintf(text, sizeof text, format, static_cast<double>(value));
    return text;
}

void add_box(CarPart& of, const Vec& low, const Vec& high) {
    if (low[0] > high[0]) return;
    if (!of.placed()) of.low = low, of.high = high;
    for (std::size_t k = 0; k < 3; ++k) of.low[k] = (std::min)(of.low[k], low[k]), of.high[k] = (std::max)(of.high[k], high[k]);
}

void box_lamp(CarPart& of, const formats::LightDefinition& light) {
    const auto at = formats::light_place(light, light.states.front());
    const float half = light.type == 0 ? std::clamp(light.states.front().radius, 0.05f, 0.4f) : 0.12f;
    of.low = {at.x - half, at.y - half, at.z - half};
    of.high = {at.x + half, at.y + half, at.z + half};
}

constexpr std::string_view lamp_key = "lamp:", point_key = "attach:";

// A point with no model of its own to be seen by.
void box_point(CarPart& of, const glm::mat4& stands) {
    constexpr float half = 0.12f;
    of.low = {stands[3].x - half, stands[3].y - half, stands[3].z - half};
    of.high = {stands[3].x + half, stands[3].y + half, stands[3].z + half};
}

} // namespace

std::vector<std::int32_t> CarModel::branch(const std::int32_t node) const {
    std::vector<std::int32_t> out;
    if (node < 0 || static_cast<std::size_t>(node) >= nodes.size()) return out;
    std::vector<std::uint8_t> under(nodes.size(), 0); // 1 yes, 2 no
    under[static_cast<std::size_t>(node)] = 1;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        std::vector<std::size_t> way;
        auto at = static_cast<std::int32_t>(i);
        std::uint8_t answer = 2;
        while (at >= 0 && way.size() <= nodes.size()) {
            if (under[static_cast<std::size_t>(at)] != 0) {
                answer = under[static_cast<std::size_t>(at)];
                break;
            }
            way.push_back(static_cast<std::size_t>(at));
            at = nodes[static_cast<std::size_t>(at)].parent;
        }
        for (const auto one : way) under[one] = answer;
        if (under[i] == 1) out.push_back(static_cast<std::int32_t>(i));
    }
    return out;
}

std::int32_t CarModel::find(const std::string_view name) const {
    if (name.empty()) return -1;
    const auto wanted = core::fold_case(std::string(name));
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (core::fold_case(nodes[i].name) == wanted) return static_cast<std::int32_t>(i);
    return -1;
}

std::int32_t CarTree::find(const std::string_view key) const {
    for (std::size_t i = 0; i < parts.size(); ++i)
        if (parts[i].key == key) return static_cast<std::int32_t>(i);
    return -1;
}

std::int32_t CarTree::cab() const {
    for (std::size_t i = 0; i < models.size(); ++i)
        if (models[i].role == CarModel::Role::cab) return static_cast<std::int32_t>(i);
    return -1;
}

glm::mat4 CarTree::frame_of(const std::string_view node) const {
    if (node.empty() || models.empty()) return glm::mat4{1.0f};
    const auto index = models.front().find(node);
    return index < 0 || static_cast<std::size_t>(index) >= models.front().frames.size() ? glm::mat4{1.0f} : models.front().frames[static_cast<std::size_t>(index)];
}

std::int32_t CarTree::part_of(const std::int32_t model, const std::int32_t node) const {
    if (model < 0 || static_cast<std::size_t>(model) >= node_parts_.size()) return -1;
    const auto& of = node_parts_[static_cast<std::size_t>(model)];
    return node >= 0 && static_cast<std::size_t>(node) < of.size() ? of[static_cast<std::size_t>(node)] : -1;
}

// What a tree is made with: the models read, the parts added under each
// other, the nodes taken by the parts.
class CarTreeMaker {
public:
    CarTreeMaker(const core::Vfs& vfs, CarTree& tree, const formats::WagonDefinition& car, const std::atomic<bool>* cancel, const core::VirtualPath& route)
        : vfs_(vfs), tree_(tree), car_(car), cancel_(cancel), route_(route) {}

    void make();

private:
    [[nodiscard]] bool stopped() const { return cancel_ && *cancel_; }
    [[nodiscard]] CarPart& part(const std::int32_t index) { return tree_.parts[static_cast<std::size_t>(index)]; }
    [[nodiscard]] CarModel& model(const std::int32_t index) { return tree_.models[static_cast<std::size_t>(index)]; }

    std::int32_t add(const std::int32_t parent, CarPart what) {
        const auto index = static_cast<std::int32_t>(tree_.parts.size());
        // Some files give a number twice.
        if (const auto same = ++keys_[what.key]; same > 1) what.key += "#" + std::to_string(same);
        what.parent = parent;
        if (parent >= 0) {
            what.inside = what.inside || part(parent).inside;
            part(parent).children.push_back(index);
        }
        tree_.parts.push_back(std::move(what));
        return index;
    }
    // A group made when its first part is.
    std::int32_t group(const std::int32_t parent, const char* key, const char* name) {
        const std::string full = (parent >= 0 ? part(parent).key + "/" : std::string()) + key;
        if (const auto it = groups_.find(full); it != groups_.end()) return it->second;
        const auto made = add(parent, {.kind = CarPartKind::group, .key = full, .name = name});
        groups_.emplace(full, made);
        return made;
    }
    static void box(CarPart& of, const Vec& low, const Vec& high) { add_box(of, low, high); }
    // A place with a small box round it, in the space of `of` (a turned cab's).
    void place(CarPart& of, const Vec& at, const float half, const bool turned) {
        const Vec here{turned ? -at[0] : at[0], at[1], turned ? -at[2] : at[2]};
        box(of, {here[0] - half, here[1] - half, here[2] - half}, {here[0] + half, here[1] + half, here[2] + half});
    }
    // `node` and all under it are this part's; "" the nodes' box.
    void take(const std::int32_t index, const std::int32_t of_model, const std::int32_t node) {
        if (node < 0) return;
        auto& one = part(index);
        one.model = of_model;
        const auto& m = model(of_model);
        for (const auto under : m.branch(node)) {
            if (std::find(one.nodes.begin(), one.nodes.end(), under) == one.nodes.end()) one.nodes.push_back(under);
            const auto& n = m.nodes[static_cast<std::size_t>(under)];
            if (n.drawn()) box(one, n.low, n.high);
        }
        tops_[{of_model, node}] = index;
    }
    // A shape the car's files name, as the game looks for it; beside the
    // car when it is nowhere.
    [[nodiscard]] std::optional<core::VirtualPath> named_shape(const std::string& name) const {
        if (auto path = assets::freight_model_path(vfs_, tree_.item.folder, name); !path.empty()) return path;
        return folder_.resolve(name);
    }
    std::int32_t add_model(CarModel::Role role, const std::optional<core::VirtualPath>& path, bool turned, const glm::mat4& at = glm::mat4{1.0f});
    void model_part(std::int32_t index, std::int32_t of_model);
    void body(std::int32_t root);
    void running_gear(std::int32_t root, std::int32_t of_model);
    void pantographs(std::int32_t root, std::int32_t of_model);
    void mirrors(std::int32_t root, std::int32_t of_model);
    template <typename Door> void doors(std::int32_t under, std::int32_t of_model, const char* key, const std::vector<Door>& doors);
    void ends(std::int32_t root, std::int32_t of_model, const formats::ExteriorDetails& details);
    void lamps(std::int32_t root);
    void loads(std::int32_t root, const formats::ExteriorDetails& details);
    void points(std::int32_t root);
    void cab(std::int32_t root);
    void controls(std::int32_t branch, std::int32_t of_model, const formats::CabDescription& cab);
    void instruments(std::int32_t branch, std::int32_t of_model, const formats::CabDescription& cab);
    void rooms(std::int32_t branch, std::int32_t of_model, const formats::CabDescription& cab);
    void nodes_of(std::int32_t part_index, std::int32_t of_model);
    void settle();

    const core::Vfs& vfs_;
    CarTree& tree_;
    const formats::WagonDefinition& car_;
    const std::atomic<bool>* cancel_ = nullptr;
    const core::VirtualPath& route_;
    core::VirtualPath folder_;
    std::vector<assets::MirrorFace> mirrors_; // of the body
    std::map<std::string, std::int32_t> groups_;
    std::map<std::string, int> keys_; // how often each was given
    std::map<std::pair<std::int32_t, std::int32_t>, std::int32_t> tops_; // a node a part stands for
    std::map<std::int32_t, std::int32_t> model_parts_;                   // a model's own part
};

std::int32_t CarTreeMaker::add_model(const CarModel::Role role, const std::optional<core::VirtualPath>& path, const bool turned, const glm::mat4& at) {
    CarModel out;
    out.role = role;
    out.turned = turned;
    const auto index = static_cast<std::int32_t>(tree_.models.size());
    if (!path) {
        out.error = tr("its name is no path");
        tree_.models.push_back(std::move(out));
        return index;
    }
    out.path = *path;
    // A repaint is drawn from the shape it names.
    auto shape = *path;
    if (core::fold_case(std::string(shape.extension())) == ".repaint") {
        const auto text = vfs_.read(shape);
        const auto repaint = text ? formats::parse_repaint(*text) : formats::Repaint{};
        if (const auto named = repaint.ok() ? shape.parent().resolve(repaint.shape) : std::nullopt) shape = *named;
    }
    if (!assets::exists(vfs_, shape)) {
        out.error = trf("the model is not there: %s", shape.str().c_str());
        tree_.models.push_back(std::move(out));
        return index;
    }
    const auto source = assets::load_msts_shape(vfs_, shape).model;
    if (!source.ok()) {
        out.error = trf("the model is not read: %s", source.error.c_str());
        tree_.models.push_back(std::move(out));
        return index;
    }
    if (role == CarModel::Role::body) mirrors_ = assets::mirror_faces(source, car_.mirrors);
    const auto count = source.nodes.size();
    const auto parent_of = [&](const std::size_t n) {
        const auto parent = n < source.parents.size() ? source.parents[n] : -1;
        return parent >= 0 && static_cast<std::size_t>(parent) < count && static_cast<std::size_t>(parent) != n ? parent : -1;
    };
    const auto base = turned ? glm::rotate(at, 3.14159265f, glm::vec3{0.0f, 1.0f, 0.0f}) : at;
    std::vector<glm::mat4> world(count, glm::mat4{1.0f});
    out.nodes.resize(count);
    for (std::size_t n = 0; n < count; ++n) {
        auto& node = out.nodes[n];
        node.name = source.nodes[n].name;
        node.parent = parent_of(n);
        auto place = matrix_of(source.nodes[n]);
        std::size_t guard = 0;
        for (auto up = node.parent; up >= 0 && guard <= count; up = parent_of(static_cast<std::size_t>(up)), ++guard) place = matrix_of(source.nodes[static_cast<std::size_t>(up)]) * place;
        if (guard > count) node.parent = -1; // a ring in a broken file: a root
        world[n] = base * place;
        node.at = from_glm(glm::vec3{world[n][3]});
        if (role == CarModel::Role::body) out.frames.push_back(attach_frame(world[n]));
        node.low = {1.0f, 1.0f, 1.0f};
        node.high = {-1.0f, -1.0f, -1.0f};
    }
    // The nearest level's triangles, by node.
    std::vector<std::vector<const assets::Draw*>> draws(count);
    for (const auto& draw : source.draws)
        if (draw.level == 0 && draw.node >= 0 && static_cast<std::size_t>(draw.node) < count) draws[static_cast<std::size_t>(draw.node)].push_back(&draw);
    for (std::size_t n = 0; n < count; ++n) {
        auto& node = out.nodes[n];
        node.first = static_cast<std::uint32_t>(out.triangles.size());
        glm::vec3 low{1e9f}, high{-1e9f};
        for (const auto* draw : draws[n]) {
            const auto end = (std::min)(static_cast<std::size_t>(draw->first_index) + draw->index_count, source.indices.size());
            for (std::size_t i = draw->first_index; i + 2 < end; i += 3) {
                std::array<float, 9> triangle{};
                bool good = true;
                for (std::size_t k = 0; k < 3 && good; ++k) {
                    const auto v = source.indices[i + k];
                    good = v < source.vertices.size();
                    if (!good) break;
                    const auto& p = source.vertices[v].position;
                    const auto q = glm::vec3{world[n] * glm::vec4{p[0], p[1], p[2], 1.0f}};
                    good = std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
                    if (!good) break;
                    triangle[k * 3] = q.x, triangle[k * 3 + 1] = q.y, triangle[k * 3 + 2] = q.z;
                    low = glm::min(low, q);
                    high = glm::max(high, q);
                }
                if (good) out.triangles.push_back(triangle);
            }
        }
        node.count = static_cast<std::uint32_t>(out.triangles.size()) - node.first;
        if (node.count > 0) node.low = from_glm(low), node.high = from_glm(high);
    }
    tree_.models.push_back(std::move(out));
    return index;
}

// A model's own part: its file, its size, why it is not there.
void CarTreeMaker::model_part(const std::int32_t index, const std::int32_t of_model) {
    auto& one = part(index);
    const auto& m = model(of_model);
    one.model = of_model;
    one.note = std::string(m.path.filename());
    model_parts_[of_model] = index;
    one.facts.emplace_back(tr("Model"), m.path.str());
    if (!m.ok()) {
        one.facts.emplace_back(tr("Not shown"), m.error);
        return;
    }
    for (std::size_t n = 0; n < m.nodes.size(); ++n) {
        one.nodes.push_back(static_cast<std::int32_t>(n));
        if (m.nodes[n].drawn()) box(one, m.nodes[n].low, m.nodes[n].high);
    }
    one.facts.emplace_back(tr("Triangles near by"), std::to_string(m.triangles.size()));
}

void CarTreeMaker::running_gear(const std::int32_t root, const std::int32_t of_model) {
    const auto& m = model(of_model);
    struct Found {
        std::int32_t node;
        std::string name;
        float z;
    };
    std::vector<Found> bogies, wheels;
    std::set<std::string> seen;
    for (std::size_t n = 0; n < m.nodes.size(); ++n) {
        const auto name = core::fold_case(m.nodes[n].name);
        const bool bogie = name.starts_with("bogie"), wheel = name.starts_with("wheels");
        // The first of a name is the nearest level's.
        if ((!bogie && !wheel) || !seen.insert(name).second) continue;
        const auto& node = m.nodes[n];
        (bogie ? bogies : wheels).push_back({static_cast<std::int32_t>(n), name, node.at[2]});
    }
    const auto front_first = [](const Found& a, const Found& b) { return a.z > b.z; };
    std::stable_sort(bogies.begin(), bogies.end(), front_first);
    std::stable_sort(wheels.begin(), wheels.end(), front_first);
    std::vector<std::int32_t> bogie_parts;
    for (std::size_t i = 0; i < bogies.size(); ++i) {
        const auto index = add(group(root, "bogies", tr("Running gear")), {.kind = CarPartKind::bogie,
                                                                           .key = "bogie:" + bogies[i].name,
                                                                           .name = trf("Bogie %zu", i + 1),
                                                                           .note = m.nodes[static_cast<std::size_t>(bogies[i].node)].name});
        take(index, of_model, bogies[i].node);
        bogie_parts.push_back(index);
    }
    for (std::size_t i = 0; i < wheels.size(); ++i) {
        // Its bogie: the one it hangs under, else the one its number names
        // ("wheels21": the first axle of bogie 2).
        std::int32_t under = -1;
        for (auto up = m.nodes[static_cast<std::size_t>(wheels[i].node)].parent; up >= 0 && under < 0; up = m.nodes[static_cast<std::size_t>(up)].parent)
            for (std::size_t b = 0; b < bogies.size(); ++b)
                if (bogies[b].node == up) under = bogie_parts[b];
        const auto digits = wheels[i].name.substr(6);
        for (std::size_t b = 0; b < bogies.size() && under < 0; ++b)
            if (digits.size() == 2 && !bogies[b].name.empty() && bogies[b].name.back() == digits.front()) under = bogie_parts[b];
        const auto index = add(under >= 0 ? under : group(root, "bogies", tr("Running gear")),
                               {.kind = CarPartKind::axle,
                                .key = "axle:" + wheels[i].name,
                                .name = trf("Wheel set %zu", i + 1),
                                .note = m.nodes[static_cast<std::size_t>(wheels[i].node)].name,
                                .fields = {"wheel_radius"}});
        take(index, of_model, wheels[i].node);
        part(index).facts.emplace_back(tr("From the middle"), trf("%.2f m", static_cast<double>(wheels[i].z)));
    }
}

// The side mirrors, found by the model or marked by hand (formats::CarMirror).
void CarTreeMaker::mirrors(const std::int32_t root, const std::int32_t of_model) {
    for (const auto& face : mirrors_) {
        if (face.node < 0 || static_cast<std::size_t>(face.node) >= model(of_model).nodes.size()) continue;
        const auto index = add(group(root, "mirrors", tr("Side mirrors")), {.kind = CarPartKind::mirror,
                                                                            .key = mirror_key(face.node),
                                                                            .name = face.centre[0] < 0.0f ? tr("Left mirror") : tr("Right mirror"),
                                                                            .note = face.name});
        // One in a node with half of the body: a click on the body is still the body's.
        if (face.own_node) take(index, of_model, face.node);
        else part(index).nodes = {face.node};
        auto& one = part(index);
        one.model = of_model;
        one.glass = face.centre;
        one.low = {1.0f, 1.0f, 1.0f}, one.high = {-1.0f, -1.0f, -1.0f}; // its glass alone, not its arm
        place(one, face.centre, 0.5f * std::sqrt(face.area), false);
        const bool by_hand = std::any_of(car_.mirrors.begin(), car_.mirrors.end(), [&](const formats::CarMirror& mark) { return mark.mirror && core::fold_case(mark.node) == core::fold_case(face.name); });
        one.facts.emplace_back(tr("Mirror"), by_hand ? tr("marked by hand") : tr("by its name and form"));
        one.facts.emplace_back(tr("Glass"), trf("%.3f m²", static_cast<double>(face.area)));
    }
}

void CarTreeMaker::pantographs(const std::int32_t root, const std::int32_t of_model) {
    const auto& m = model(of_model);
    std::map<int, std::vector<std::int32_t>> by_number;
    std::set<std::string> seen;
    for (std::size_t n = 0; n < m.nodes.size(); ++n) {
        const auto name = core::fold_case(m.nodes[n].name);
        if (!name.starts_with("pantograph") || !seen.insert(name).second) continue;
        const auto number = number_of(name, true);
        by_number[number < 1 || number > 8 ? 1 : number].push_back(static_cast<std::int32_t>(n));
    }
    for (const auto& [number, nodes] : by_number) {
        const auto index = add(group(root, "pantographs", tr("Pantographs")), {.kind = CarPartKind::pantograph,
                                                                               .key = "pantograph:" + std::to_string(number),
                                                                               .name = trf("Pantograph %d", number),
                                                                               .note = m.nodes[static_cast<std::size_t>(nodes.front())].name,
                                                                               .fields = {"pantograph_raise_time"}});
        for (const auto node : nodes) take(index, of_model, node);
        if (car_.engine && (car_.engine->exclude_pantographs & (1u << (number - 1))) != 0)
            part(index).facts.emplace_back(tr("Raised"), tr("never: the file leaves it out"));
    }
}

namespace {

// What a door joins: the files' words, or a room's name.
std::string side_of(const std::string& name) {
    static constexpr std::pair<std::string_view, const char*> known[] = {
        {"ext_wag", "outside"}, {"exterior", "outside"}, {"interior", "inside"}, {"wagon_front", "the car ahead"}, {"wagon_back", "the car behind"}};
    const auto folded = core::fold_case(name);
    for (const auto& [key, words] : known)
        if (folded == key) return tr(words);
    return name;
}

// Who opens a door, and how long it takes.
void door_facts(CarPart& part, const std::uint32_t side, const bool by_hand, const float seconds) {
    part.facts.emplace_back(tr("Opens"), by_hand && side == 0 ? tr("by hand") : side == 1 ? tr("with the train's left doors") : side == 2 ? tr("with the train's right doors") : tr("only by the DLL"));
    if (seconds > 0.0f) part.facts.emplace_back(tr("Takes"), trf("%.1f s", static_cast<double>(seconds)));
}

} // namespace

// The outside's doors and the cab's alike. A leaf or a handle that moves
// with another stands under it.
template <typename Door> void CarTreeMaker::doors(const std::int32_t under, const std::int32_t of_model, const char* key, const std::vector<Door>& doors) {
    const auto& m = model(of_model);
    std::size_t number = 0;
    std::map<std::int32_t, std::int32_t> made;
    for (const bool followers : {false, true}) {
        for (std::size_t i = 0; i < doors.size(); ++i) {
            const auto& door = doors[i];
            const auto node = m.find(door.name);
            if ((door.parent >= 0 && door.parent != static_cast<std::int32_t>(i)) != followers || (node < 0 && !door.has_position)) continue;
            const auto over = followers ? made.find(door.parent) : made.end();
            CarPart one{.kind = CarPartKind::door, .key = key + std::to_string(i), .note = door.name};
            one.name = over != made.end() ? std::string(tr("Moves with it")) : trf("Door %zu", ++number);
            const auto index = add(over != made.end() ? over->second : group(under, "doors", tr("Doors")), std::move(one));
            made.emplace(static_cast<std::int32_t>(i), index);
            if (node >= 0) take(index, of_model, node);
            if (!part(index).placed() && door.has_position) place(part(index), door.position, 0.3f, m.turned);
            if (!door.from.empty() || !door.to.empty()) part(index).facts.emplace_back(tr("Joins"), side_of(door.from) + " — " + side_of(door.to));
            if (over == made.end()) door_facts(part(index), door.global_id, door.can_be_opened, door.anim_time);
        }
    }
}

void CarTreeMaker::ends(const std::int32_t root, const std::int32_t of_model, const formats::ExteriorDetails& details) {
    // RTS: couplings[0] at the joint behind the car, [1] at the one ahead.
    const auto couplers = group(root, "couplers", tr("Couplers and hoses"));
    std::int32_t at_end[2];
    for (const int end : {1, 0}) {
        const auto& coupling = car_.couplings[static_cast<std::size_t>(end)];
        const auto which = std::to_string(end);
        at_end[end] = add(couplers, {.kind = CarPartKind::coupler,
                                     .key = "coupler:" + which,
                                     .name = end == 1 ? tr("Front coupler") : tr("Rear coupler"),
                                     .note = coupler_name(coupling.type),
                                     .fields = {"couplings." + std::to_string(end + 1) + "."}});
        if (car_.length > 0.0f) place(part(at_end[end]), {0.0f, 1.05f, (end == 1 ? 0.5f : -0.5f) * car_.length}, 0.25f, false);
    }
    static constexpr std::pair<std::string_view, const char*> known[] = {
        {"brakepipe", "Brake pipe's hose"}, {"chargingpipe", "Main reservoir pipe's hose"}, {"epbrake", "Electric brake's cable"},
        {"endvalve", "End cock"},           {"smecable", "Multiple unit cable"},            {"hvcable", "High voltage cable"},
        {"couplinglock", "Uncoupling lever"}, {"drag", "Wheel chock"},                      {"handbrake", "Handbrake"}};
    for (std::size_t i = 0; i < details.wagon_objects.size(); ++i) {
        const auto& object = details.wagon_objects[i];
        const bool lettered = !object.kind.empty() && (object.kind.back() == 'a' || object.kind.back() == 'b');
        const auto kind = std::string_view(object.kind).substr(0, object.kind.size() - (lettered ? 1 : 0));
        const char* name = nullptr;
        for (const auto& [key, words] : known)
            if (kind == key || object.kind == key) name = words;
        const bool front = lettered && object.kind.back() == 'a';
        // A coupler's own at its end; the chocks and the handbrake are the wheels'.
        const bool of_wheels = kind == "drag" || kind == "handbrake" || object.kind == "handbrake";
        const auto index = add(of_wheels ? group(root, "bogies", tr("Running gear")) : lettered ? at_end[front ? 1 : 0] : couplers,
                               {.kind = CarPartKind::fitting, .key = "object:" + std::to_string(i), .name = name ? std::string(tr(name)) : object.kind, .note = object.nodes.empty() ? object.shape : object.nodes.front()});
        if (of_model >= 0)
            for (const auto& node : object.nodes) take(index, of_model, model(of_model).find(node));
        part(index).facts.emplace_back(tr("States"), std::to_string(object.num_states));
        if (object.shape.empty()) continue;
        // A model of its own, where the car's .sd puts it.
        auto at = glm::translate(glm::mat4{1.0f}, to_glm(object.position));
        at = glm::rotate(at, glm::radians(object.direction[1]), glm::vec3{0.0f, 1.0f, 0.0f});
        at = glm::rotate(at, glm::radians(object.direction[0]), glm::vec3{1.0f, 0.0f, 0.0f});
        at = glm::rotate(at, glm::radians(object.direction[2]), glm::vec3{0.0f, 0.0f, 1.0f});
        const auto own = add_model(CarModel::Role::object, named_shape(object.shape), false, at);
        model_part(index, own);
    }
}

void CarTreeMaker::lamps(const std::int32_t root) {
    std::size_t number = 0;
    for (std::size_t i = 0; i < car_.lights.size(); ++i) {
        const auto& light = car_.lights[i];
        if (light.states.empty()) continue;
        ++number;
        const bool glow = light.type == 0;
        const auto index = add(group(root, "lamps", tr("Lamps")), {.kind = CarPartKind::lamp,
                                                                   .key = "lamp:" + std::to_string(i),
                                                                   .name = !light.name.empty() ? light.name : glow ? trf("Glow %zu", number) : trf("Beam %zu", number),
                                                                   .note = light.name.empty() ? std::string() : glow ? tr("glow") : tr("beam")});
        const auto& state = light.states.front();
        box_lamp(part(index), light);
        char colour[16];
        std::snprintf(colour, sizeof colour, "#%06X", static_cast<unsigned>(state.colour & 0xFFFFFFu));
        part(index).facts.emplace_back(tr("Colour"), colour);
        part(index).facts.emplace_back(glow ? tr("Size") : tr("Reaches"), trf("%.2f m", static_cast<double>(state.radius)));
        if (!glow && state.angle > 0.0f) part(index).facts.emplace_back(tr("Half its angle"), decimal(state.angle, "%.0f°"));
        if (light.states.size() > 1) part(index).facts.emplace_back(tr("States"), std::to_string(light.states.size()));
    }
}

void CarTreeMaker::loads(const std::int32_t root, const formats::ExteriorDetails&) {
    if (car_.freight_shape.empty()) return;
    // A load where the car is for one, by its Type; another car's (a
    // locomotive's details, its shadow) is only one more model.
    const bool freight = car_.kind == formats::WagonKind::freight || car_.kind == formats::WagonKind::tender;
    const auto of_model = add_model(CarModel::Role::load, named_shape(car_.freight_shape), false, car_place_matrix(car_.freight_place));
    model(of_model).stands = car_place_matrix(car_.freight_place);
    const auto index = add(root, {.kind = CarPartKind::model, .key = "load", .name = freight ? tr("Its own load") : tr("An additional model"), .fields = {"freight_shape"}});
    model_part(index, of_model);
}

void CarTreeMaker::points(const std::int32_t root) {
    // The group is there with none in it: the window makes the first one there.
    const auto all = group(root, "points", tr("Attachment points"));
    for (const auto& point : car_.attached) {
        if (stopped()) return;
        const auto stands = tree_.frame_of(point.node) * car_place_matrix(point.place);
        const auto index = add(all, {.kind = CarPartKind::point, .key = attach_key(point.name), .name = point.name});
        if (!point.node.empty() && model(0).ok() && model(0).find(point.node) < 0) part(index).facts.emplace_back(tr("Moves with"), trf("The model has no node %s: it stands on the car", point.node.c_str()));
        if (point.model.empty()) {
            box_point(part(index), stands);
            continue;
        }
        const auto path = assets::car_model_path(vfs_, tree_.item.folder, point.model, route_);
        const auto of_model = add_model(CarModel::Role::point, path.empty() ? core::VirtualPath::parse(point.model) : std::optional(path), false, stands);
        model(of_model).stands = stands;
        model(of_model).seen = point.shown;
        model_part(index, of_model);
        if (!part(index).placed()) box_point(part(index), stands);
    }
}

void CarTreeMaker::controls(const std::int32_t branch, const std::int32_t of_model, const formats::CabDescription& cab) {
    const auto& m = model(of_model);
    std::map<std::uint32_t, std::int32_t> made;
    // Those that follow another stand under it, after it.
    for (const bool followers : {false, true}) {
        for (std::size_t i = 0; i < cab.switches.size(); ++i) {
            const auto& one = cab.switches[i];
            const auto leader = cab.root_switch(one.id);
            if ((leader != one.id) != followers) continue;
            const auto node = m.find(one.name);
            auto hint = trimmed(one.hint);
            if (node < 0 && hint.empty() && one.radius <= 0.0f && one.keys.empty()) continue; // a number the file only counts
            const auto over = made.find(leader);
            const auto index = add(followers && over != made.end() ? over->second : group(branch, "controls", tr("Handles and switches")),
                                   {.kind = CarPartKind::control, .key = "control:" + std::to_string(one.id), .name = !hint.empty() ? hint : !one.name.empty() ? one.name : trf("Control %u", one.id), .note = hint.empty() ? std::string() : one.name});
            made.emplace(one.id, index);
            if (node >= 0) take(index, of_model, node);
            if (!part(index).placed() && (one.position[0] != 0.0f || one.position[1] != 0.0f || one.position[2] != 0.0f))
                place(part(index), one.position, std::clamp(one.radius, 0.01f, 0.3f), m.turned);
            auto& facts = part(index).facts;
            facts.emplace_back(tr("Number"), std::to_string(one.id));
            facts.emplace_back(tr("Positions"), std::to_string(one.num_states));
            std::string words;
            for (std::size_t k = 0; k < one.state_hints.size(); ++k)
                if (const auto word = unbracketed(one.state_hints[k]); !word.empty()) words += (words.empty() ? "" : "\n") + std::to_string(k) + " — " + word;
            if (!words.empty()) facts.emplace_back(tr("What they are"), words);
            std::string keys;
            for (const auto& key : one.keys) keys += (keys.empty() ? "" : ", ") + key;
            if (!keys.empty()) facts.emplace_back(tr("Keys"), keys);
        }
    }
}

void CarTreeMaker::instruments(const std::int32_t branch, const std::int32_t of_model, const formats::CabDescription& cab) {
    const auto& m = model(of_model);
    for (const auto& one : cab.displays) {
        auto node = m.find(one.name);
        for (std::size_t k = 0; k < one.state_nodes.size() && node < 0; ++k) node = m.find(one.state_nodes[k]);
        auto hint = trimmed(one.hint);
        if (node < 0 && hint.empty() && !one.screen.present) continue;
        const char* kind = one.type == formats::CabDisplayType::arrow ? tr("a needle") : one.type == formats::CabDisplayType::screen ? tr("a screen") : one.type == formats::CabDisplayType::display ? tr("digits") : tr("a lamp");
        const auto index = add(group(branch, "instruments", tr("Instruments")),
                               {.kind = CarPartKind::instrument, .key = "instrument:" + std::to_string(one.id), .name = !hint.empty() ? hint : !one.name.empty() ? one.name : trf("Instrument %u", one.id), .note = kind});
        take(index, of_model, m.find(one.name));
        for (const auto& name : one.state_nodes) take(index, of_model, m.find(name));
        auto& p = part(index);
        if (one.screen.present)
            for (const auto& corner : {one.screen.top_left, one.screen.top_right, one.screen.bottom_right}) place(p, corner, 0.01f, m.turned);
        if (!p.placed() && (one.position[0] != 0.0f || one.position[1] != 0.0f || one.position[2] != 0.0f)) place(p, one.position, std::clamp(one.radius, 0.01f, 0.3f), m.turned);
        p.facts.emplace_back(tr("Number"), std::to_string(one.id));
        if (!one.name.empty() && !hint.empty()) p.facts.emplace_back(tr("Node"), one.name);
        if (one.type == formats::CabDisplayType::arrow && one.range[1] != one.range[0])
            p.facts.emplace_back(tr("Shows"), decimal(one.range[0], "%g") + " … " + decimal(one.range[1], "%g"));
        if (one.screen.present) p.facts.emplace_back(tr("Things on it"), std::to_string(one.screen.objects.size()));
    }
}

void CarTreeMaker::rooms(const std::int32_t branch, const std::int32_t of_model, const formats::CabDescription& cab) {
    const auto& m = model(of_model);
    doors(branch, of_model, "cab_door:", cab.doors);
    std::size_t number = 0;
    for (std::size_t i = 0; i < cab.windows.size(); ++i) {
        const auto& window = cab.windows[i];
        const auto node = m.find(window.name);
        if (node < 0 && !window.has_position) continue;
        const auto index = add(group(branch, "windows", tr("Windows")), {.kind = CarPartKind::window, .key = "window:" + std::to_string(i), .name = trf("Window %zu", ++number), .note = window.name});
        if (node >= 0) take(index, of_model, node);
        if (!part(index).placed() && window.has_position) place(part(index), window.position, 0.3f, m.turned);
        part(index).facts.emplace_back(tr("Opens"), window.can_open ? tr("by hand") : tr("does not open"));
    }
    number = 0;
    for (std::size_t i = 0; i < cab.lights.size(); ++i) {
        const auto& light = cab.lights[i];
        const auto index = add(group(branch, "lights", tr("Inside lights")), {.kind = CarPartKind::light, .key = "light:" + std::to_string(i), .name = trf("Light %zu", ++number), .note = light.name});
        place(part(index), light.position, 0.1f, m.turned);
        if (light.global_id != 0) part(index).facts.emplace_back(tr("Its group"), std::to_string(light.global_id));
    }
    for (std::size_t i = 0; i < cab.areas.size(); ++i) {
        const auto& area = cab.areas[i];
        const auto index = add(group(branch, "rooms", tr("Rooms")), {.kind = CarPartKind::room, .key = "room:" + std::to_string(i), .name = area.name.empty() ? trf("Room %zu", i + 1) : area.name});
        const float sign = m.turned ? -1.0f : 1.0f;
        const auto sides = std::minmax(sign * area.x1, sign * area.x2), along = std::minmax(sign * area.z1, sign * area.z2);
        const auto& whole = part(branch);
        const float floor = whole.placed() ? whole.low[1] : 1.2f, top = whole.placed() ? whole.high[1] : 3.4f;
        box(part(index), {sides.first, floor, along.first}, {sides.second, top, along.second});
        part(index).facts.emplace_back(tr("Floor"), trf("%.1f × %.1f m", static_cast<double>(sides.second - sides.first), static_cast<double>(along.second - along.first)));
    }
    for (std::size_t i = 0; i < cab.seats.size(); ++i) {
        const auto index = add(group(branch, "seats", tr("Passengers' seats")), {.kind = CarPartKind::seat, .key = "seat:" + std::to_string(i), .name = trf("Seat %zu", i + 1)});
        place(part(index), cab.seats[i].seated, 0.22f, m.turned);
    }
}

void CarTreeMaker::cab(const std::int32_t root) {
    const bool cabin = car_.engine && !car_.engine->cabin.empty();
    if (!cabin && car_.interior.empty()) return;
    const auto of_model = add_model(CarModel::Role::cab, folder_.resolve(cabin ? car_.engine->cabin : car_.interior), cabin ? car_.engine->cabin_param == 1 : car_.interior_flipped != 0);
    const auto branch = add(root, {.kind = CarPartKind::model, .key = "cab", .name = cabin ? tr("Cab") : tr("Salon"), .inside = true, .fields = {cabin ? "engine.cabin" : "interior"}});
    model_part(branch, of_model);
    if (!model(of_model).ok()) return;
    // The description beside the shape, or the one its repaint names.
    const auto bytes = vfs_.read(formats::shape_description(vfs_, model(of_model).path));
    if (bytes) {
        const auto cab = formats::parse_cab_description(*bytes);
        const bool turned = model(of_model).turned;
        for (std::size_t i = 0; i < cab.chairs.size(); ++i) {
            const auto& chair = cab.chairs[i];
            const auto index = add(group(branch, "chairs", tr("Driver's places")), {.kind = CarPartKind::chair, .key = "chair:" + std::to_string(i), .name = chair.name.empty() ? trf("Place %zu", i + 1) : trimmed(chair.name)});
            place(part(index), chair.seated, 0.22f, turned);
        }
        if (!cab.chairs.empty()) {
            const auto& at = cab.chairs.front().seated;
            tree_.seat = Vec{turned ? -at[0] : at[0], at[1] + seated_eye, turned ? -at[2] : at[2]};
        }
        // A salon: by a passenger's seat, looking at it.
        if (!tree_.seat && !cab.seats.empty()) {
            const auto &by = cab.seats.front().aisle, &at = cab.seats.front().seated;
            const float sign = turned ? -1.0f : 1.0f;
            tree_.seat = Vec{sign * by[0], by[1] + standing_eye, sign * by[2]};
            tree_.seat_ahead = Vec{sign * at[0], at[1] + 0.4f, sign * at[2]};
        }
        controls(branch, of_model, cab);
        instruments(branch, of_model, cab);
        rooms(branch, of_model, cab);
    }
    if (!tree_.seat) {
        const auto& p = part(branch);
        if (p.placed()) tree_.seat = Vec{0.5f * (p.low[0] + p.high[0]), p.low[1] + 0.6f * (p.high[1] - p.low[1]), 0.5f * (p.low[2] + p.high[2])};
    }
}

// The model's own nodes: each under the part or the node it hangs from; those
// that draw nothing and hold nothing are left out.
void CarTreeMaker::nodes_of(const std::int32_t part_index, const std::int32_t of_model) {
    const auto count = model(of_model).nodes.size();
    if (count == 0) return;
    std::vector<std::uint8_t> worth(count, 0);
    for (std::size_t n = 0; n < count; ++n) {
        const auto& m = model(of_model);
        if (!m.nodes[n].drawn()) continue;
        std::size_t guard = 0;
        for (auto at = static_cast<std::int32_t>(n); at >= 0 && worth[static_cast<std::size_t>(at)] == 0 && guard <= count; at = m.nodes[static_cast<std::size_t>(at)].parent, ++guard)
            worth[static_cast<std::size_t>(at)] = 1;
    }
    std::vector<std::int32_t> placed(count, -1);
    std::int32_t all = -1;
    const std::function<std::int32_t(std::int32_t, std::size_t)> put = [&](const std::int32_t node, const std::size_t depth) -> std::int32_t {
        const auto n = static_cast<std::size_t>(node);
        if (placed[n] >= 0) return placed[n];
        if (const auto top = tops_.find({of_model, node}); top != tops_.end()) return placed[n] = top->second;
        const auto parent = model(of_model).nodes[n].parent;
        std::int32_t under = parent >= 0 && depth < 256 ? put(parent, depth + 1) : -1;
        if (under < 0) under = all >= 0 ? all : (all = add(part_index, {.kind = CarPartKind::group, .key = part(part_index).key + "/nodes", .name = tr("The model's nodes")}));
        const auto& source = model(of_model).nodes[n];
        CarPart one{.kind = CarPartKind::node, .key = "node:" + std::to_string(of_model) + ":" + std::to_string(node), .name = source.name.empty() ? trf("node %d", node) : source.name};
        if (source.drawn()) one.facts.emplace_back(tr("Triangles near by"), std::to_string(source.count));
        const auto index = add(under, std::move(one));
        auto& made = part(index);
        made.model = of_model;
        for (const auto each : model(of_model).branch(node)) {
            made.nodes.push_back(each);
            const auto& inner = model(of_model).nodes[static_cast<std::size_t>(each)];
            if (inner.drawn()) box(made, inner.low, inner.high);
        }
        return placed[n] = index;
    };
    for (std::size_t n = 0; n < count; ++n)
        if (worth[n]) (void)put(static_cast<std::int32_t>(n), 0);
}

// The nearest part of every node; the groups' boxes.
void CarTreeMaker::settle() {
    tree_.node_parts_.resize(tree_.models.size());
    for (std::size_t m = 0; m < tree_.models.size(); ++m) {
        const auto& nodes = tree_.models[m].nodes;
        auto& of = tree_.node_parts_[m];
        of.assign(nodes.size(), -1);
        const auto whole = model_parts_.find(static_cast<std::int32_t>(m));
        for (std::size_t n = 0; n < nodes.size(); ++n) {
            std::size_t guard = 0;
            for (auto at = static_cast<std::int32_t>(n); at >= 0 && of[n] < 0 && guard <= nodes.size(); at = nodes[static_cast<std::size_t>(at)].parent, ++guard)
                if (const auto top = tops_.find({static_cast<std::int32_t>(m), at}); top != tops_.end()) of[n] = top->second;
            if (of[n] < 0 && whole != model_parts_.end()) of[n] = whole->second;
        }
    }
    tree_.box_groups();
}

void CarTreeMaker::body(const std::int32_t root) {
    const auto of_model = add_model(CarModel::Role::body, car_.shape.empty() ? std::nullopt : folder_.resolve(car_.shape), false);
    const auto index = add(root, {.kind = CarPartKind::model, .key = "body", .name = tr("Body"), .fields = {"shape", "width", "height"}});
    if (car_.shape.empty()) model(of_model).error = tr("the car's file names no model");
    model_part(index, of_model);
    formats::ExteriorDetails details;
    if (model(of_model).ok())
        if (const auto bytes = vfs_.read(formats::shape_description(vfs_, model(of_model).path))) details = formats::parse_exterior_details(*bytes);
    running_gear(root, of_model);
    pantographs(root, of_model);
    mirrors(root, of_model);
    doors(root, of_model, "door:", details.door_details);
    if (stopped()) return;
    ends(root, of_model, details);
    lamps(root);
    if (stopped()) return;
    loads(root, details);
    if (stopped()) return;
    points(root);
    if (stopped()) return;
    cab(root);
}

void CarTreeMaker::make() {
    folder_ = core::VirtualPath::parse("TRAINS/TRAINSET/" + tree_.item.folder).value_or(core::VirtualPath{});
    const auto root = add(-1, {.kind = CarPartKind::car, .key = "car", .name = car_.display_name.empty() ? tree_.item.name : car_.display_name, .note = tree_.item.name + (tree_.item.engine ? ".eng" : ".wag")});
    body(root);
    if (stopped()) return;
    for (const auto& [of_model, index] : std::map<std::int32_t, std::int32_t>(model_parts_))
        if (model(of_model).role != CarModel::Role::point) nodes_of(index, of_model); // what stands on a point is whole
    settle();
}

CarTree read_car_tree(const core::Vfs& vfs, const StockItem& item, const formats::WagonDefinition& car, const std::atomic<bool>* cancel, const core::VirtualPath& route) {
    CarTree tree;
    tree.item = item;
    if (!car.ok()) {
        tree.error = car.error;
        return tree;
    }
    CarTreeMaker(vfs, tree, car, cancel, route).make();
    return tree;
}

void CarTree::box_groups() {
    const auto grouped = [](const CarPart& part) { return part.kind == CarPartKind::group || part.kind == CarPartKind::car; };
    for (auto& part : parts)
        if (grouped(part)) part.low = {1.0f, 1.0f, 1.0f}, part.high = {-1.0f, -1.0f, -1.0f};
    for (std::size_t i = parts.size(); i-- > 1;)
        if (auto& up = parts[static_cast<std::size_t>(parts[i].parent)]; grouped(up)) add_box(up, parts[i].low, parts[i].high);
}

std::string attach_key(const std::string_view name) {
    return std::string(point_key) + core::fold_case(name);
}

std::string mirror_key(const std::int32_t node) {
    return "mirror:" + std::to_string(node);
}

std::optional<Vec> face_centre(const CarModel& model, const std::int32_t node, const Vec& at) {
    if (node < 0 || static_cast<std::size_t>(node) >= model.nodes.size() || !model.nodes[static_cast<std::size_t>(node)].drawn()) return std::nullopt;
    // The node's triangles, which stand in the car already, as a model of one node.
    const auto& of = model.nodes[static_cast<std::size_t>(node)];
    assets::Model one;
    one.nodes.push_back({.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, .name = of.name});
    one.parents.push_back(-1);
    for (auto i = of.first; i < of.first + of.count; ++i)
        for (std::size_t k = 0; k < 9; k += 3) {
            assets::Vertex vertex{};
            for (std::size_t axis = 0; axis < 3; ++axis) vertex.position[axis] = model.triangles[i][k + axis];
            one.indices.push_back(static_cast<std::uint32_t>(one.vertices.size()));
            one.vertices.push_back(vertex);
        }
    one.draws.push_back({.index_count = static_cast<std::uint32_t>(one.indices.size()), .node = 0});
    const auto face = assets::flat_face(one, 0, at);
    return face.points.empty() ? std::nullopt : std::optional(face.centre);
}

const formats::CarAttach* attach_of(const formats::WagonDefinition& car, const std::string_view key) {
    if (!key.starts_with(point_key)) return nullptr;
    const auto it = std::find_if(car.attached.begin(), car.attached.end(), [&](const formats::CarAttach& one) { return attach_key(one.name) == key; });
    return it == car.attached.end() ? nullptr : &*it;
}

std::optional<formats::CarPlace> part_place(const formats::WagonDefinition& car, const std::string_view key) {
    if (key == "load") return car.freight_shape.empty() ? std::nullopt : std::optional(car.freight_place);
    if (const auto* point = attach_of(car, key)) return point->place;
    if (!key.starts_with(lamp_key)) return std::nullopt;
    const auto number = key.substr(lamp_key.size());
    std::size_t index = 0;
    const auto read = std::from_chars(number.data(), number.data() + number.size(), index);
    if (read.ec != std::errc() || read.ptr != number.data() + number.size() || index >= car.lights.size() || car.lights[index].states.empty()) return std::nullopt;
    return formats::light_place(car.lights[index], car.lights[index].states.front());
}

bool stand_parts(CarTree& tree, const formats::WagonDefinition& car) {
    bool moved = false;
    for (auto& part : tree.parts) {
        const auto place = part_place(car, part.key);
        if (!place) continue;
        if (part.kind == CarPartKind::lamp) {
            const auto was = part.low;
            box_lamp(part, car.lights[static_cast<std::size_t>(number_of(part.key))]);
            moved = moved || part.low != was;
            continue;
        }
        const auto* point = attach_of(car, part.key);
        const auto stands = (point ? tree.frame_of(point->node) : glm::mat4{1.0f}) * car_place_matrix(*place);
        if (point && (part.model < 0 || !tree.models[static_cast<std::size_t>(part.model)].ok())) {
            const auto was = part.low;
            box_point(part, stands);
            moved = moved || part.low != was;
            continue;
        }
        if (part.model < 0) continue;
        auto& model = tree.models[static_cast<std::size_t>(part.model)];
        if (model.stands == stands) continue;
        const auto change = stands * glm::inverse(model.stands);
        model.stands = stands;
        moved = true;
        const auto put = [&](const Vec& at) { return from_glm(glm::vec3{change * glm::vec4{to_glm(at), 1.0f}}); };
        for (auto& node : model.nodes) {
            node.at = put(node.at);
            if (!node.drawn()) continue;
            glm::vec3 low{1e9f}, high{-1e9f};
            for (auto i = node.first; i < node.first + node.count; ++i)
                for (std::size_t k = 0; k < 9; k += 3) {
                    auto& t = model.triangles[i];
                    const auto at = put({t[k], t[k + 1], t[k + 2]});
                    t[k] = at[0], t[k + 1] = at[1], t[k + 2] = at[2];
                    low = glm::min(low, to_glm(at)), high = glm::max(high, to_glm(at));
                }
            node.low = from_glm(low), node.high = from_glm(high);
        }
        for (auto& other : tree.parts) {
            if (other.model != part.model) continue;
            other.low = {1.0f, 1.0f, 1.0f}, other.high = {-1.0f, -1.0f, -1.0f};
            for (const auto node : other.nodes)
                if (const auto& of = model.nodes[static_cast<std::size_t>(node)]; of.drawn()) add_box(other, of.low, of.high);
        }
    }
    if (moved) tree.box_groups();
    return moved;
}

std::vector<bool> find_parts(const CarTree& tree, const std::string_view search) {
    std::vector<bool> shown(tree.parts.size(), false);
    std::vector<std::string> words;
    std::string word;
    for (const char c : core::fold_case(std::string(search)) + " ") {
        if (c != ' ') word += c;
        else if (!word.empty()) words.push_back(std::exchange(word, {}));
    }
    if (words.empty()) {
        shown.assign(tree.parts.size(), true);
        return shown;
    }
    for (std::size_t i = 0; i < tree.parts.size(); ++i) {
        const auto text = core::fold_case(tree.parts[i].name + " " + tree.parts[i].note);
        if (!std::all_of(words.begin(), words.end(), [&](const std::string& one) { return text.find(one) != std::string::npos; })) continue;
        for (auto at = static_cast<std::int32_t>(i); at >= 0 && !shown[static_cast<std::size_t>(at)]; at = tree.parts[static_cast<std::size_t>(at)].parent) shown[static_cast<std::size_t>(at)] = true;
    }
    return shown;
}

std::optional<CarHit> hit_car(const CarTree& tree, const std::array<float, 3>& from, const std::array<float, 3>& direction, const std::vector<bool>& shown) {
    const auto origin = to_glm(from), way = to_glm(direction);
    CarHit best{.distance = (std::numeric_limits<float>::max)(), .front = false}, back = best;
    for (std::size_t m = 0; m < tree.models.size(); ++m) {
        if (m < shown.size() && !shown[m]) continue;
        const auto& model = tree.models[m];
        for (std::size_t n = 0; n < model.nodes.size(); ++n) {
            const auto& node = model.nodes[n];
            if (!node.drawn()) continue;
            float enter = 0.0f, leave = best.distance;
            for (int axis = 0; axis < 3 && enter <= leave; ++axis) {
                const auto k = static_cast<std::size_t>(axis);
                if (std::abs(way[axis]) < 1e-12f) {
                    if (origin[axis] < node.low[k] || origin[axis] > node.high[k]) leave = -1.0f;
                    continue;
                }
                float a = (node.low[k] - origin[axis]) / way[axis], b = (node.high[k] - origin[axis]) / way[axis];
                if (a > b) std::swap(a, b);
                enter = (std::max)(enter, a - 1e-4f);
                leave = (std::min)(leave, b + 1e-4f);
            }
            if (enter > leave) continue;
            for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
                const auto& t = model.triangles[i];
                const glm::vec3 a{t[0], t[1], t[2]}, e1 = glm::vec3{t[3], t[4], t[5]} - a, e2 = glm::vec3{t[6], t[7], t[8]} - a;
                const auto p = glm::cross(way, e2);
                const float det = glm::dot(e1, p);
                if (std::abs(det) < 1e-12f) continue;
                const float inv = 1.0f / det;
                const auto s = origin - a;
                const float u = glm::dot(s, p) * inv;
                if (u < 0.0f || u > 1.0f) continue;
                const auto q = glm::cross(s, e1);
                const float v = glm::dot(way, q) * inv;
                if (v < 0.0f || u + v > 1.0f) continue;
                const float along = glm::dot(e2, q) * inv;
                if (along <= 1e-4f) continue;
                auto& nearest = det > 0.0f ? best : back;
                if (along < nearest.distance) nearest = {static_cast<std::int32_t>(m), static_cast<std::int32_t>(n), along, det > 0.0f};
            }
        }
    }
    if (best.model >= 0) return best;
    if (back.model >= 0) return back;
    return std::nullopt;
}

} // namespace openrts::editor
