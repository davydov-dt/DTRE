// The Track objects tool's platforms, sidings and level crossings
// (docs/editor.md stage 5, part 4): placed by a click on the track, the
// chosen one's values, a platform's or siding's span drawn along the track;
// their MCP tools.

#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace openrts::editor {

using ui::tr;
using ui::trf;
using namespace objects_common;

namespace {

constexpr ImU32 colour_platform = IM_COL32(255, 170, 60, 220);
constexpr ImU32 colour_siding = IM_COL32(90, 220, 230, 220);

// A text field that gives its text when left or Enter is pressed.
bool text_row(const char* label, const char* id, std::string& value) {
    ui::wrapped_text(label);
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, "%s", value.c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool given = ImGui::InputText(id, buffer, sizeof buffer, ImGuiInputTextFlags_EnterReturnsTrue);
    given = given || ImGui::IsItemDeactivatedAfterEdit();
    if (given && value != buffer) {
        value = buffer;
        return true;
    }
    return false;
}

// A number field that gives its value when left (or stepped).
bool number_row(const char* label, const char* id, double& value, const double step, const double fast, const char* format, const double low,
                const double high) {
    double now = value;
    double_row(label, id, now, step, fast, format);
    if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemEdited() && !ImGui::IsItemActive())) {
        now = std::clamp(now, low, high);
        if (now != value) {
            value = now;
            return true;
        }
    }
    return false;
}

} // namespace

// Templates

const std::vector<CrossingTemplate>& TrackObjectTools::crossing_templates() {
    const auto revision = frame_.world ? frame_.world->revision() : ~0ull;
    if (revision == crossing_templates_revision_) return crossing_templates_;
    crossing_templates_revision_ = revision;
    crossing_templates_.clear();
    auto* s = track_scene();
    if (!s) return crossing_templates_;
    std::map<std::string, CrossingTemplate> by_model;
    for (const auto* object : s->ordered()) {
        const auto* model = object->get<scene::Model>();
        if (!object->get<track::TrackLevelCrossing>() || !model || model->file.path.empty()) continue;
        auto& t = by_model[lower(model->file.path)];
        if (t.count++ == 0) {
            t.model = model->file.path;
            t.sample = object->id();
        }
    }
    for (auto& [_, t] : by_model) crossing_templates_.push_back(std::move(t));
    std::stable_sort(crossing_templates_.begin(), crossing_templates_.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
    return crossing_templates_;
}

// Platforms and sidings

std::optional<SpanSpec> TrackObjectTools::span_spec(const ObjectKey& key) {
    const auto* object = frame_.world ? frame_.world->find(key) : nullptr;
    if (!object) return std::nullopt;
    SpanSpec spec;
    if (const auto* p = object->get<track::TrackPlatform>()) {
        spec.name = p->name;
        spec.station = p->station;
        spec.length = p->length;
        spec.min_wait = p->min_wait;
        spec.passengers = p->passengers;
        return spec;
    }
    if (const auto* s = object->get<track::TrackSiding>()) {
        spec.siding = true;
        spec.name = s->name;
        spec.length = s->length;
        return spec;
    }
    return std::nullopt;
}

std::optional<ObjectKey> TrackObjectTools::place_span(const SignalPlacing& placing, const SpanSpec& spec, const std::string& name, std::string& error) {
    auto* world = frame_.world;
    if (!world || !world->active() || !track_scene()) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    std::string title = name;
    if (title.empty()) title = spec.siding ? (spec.name.empty() ? std::string(tr("Siding")) : spec.name)
                                           : (spec.station.empty() ? spec.name : spec.station + ": " + spec.name);
    if (title.empty()) title = tr("Platform");
    const auto key = world->make_object(SceneKey::track_scene(), title);
    auto* object = key ? world->find(*key) : nullptr;
    if (!object) {
        error = tr("The track scene did not take a new object.");
        world->cancel();
        return std::nullopt;
    }
    auto& a = object->add<track::TrackAttachment>();
    a.track = reflect::ObjectRef{placing.at.track};
    a.path = placing.at.path;
    a.distance = placing.at.distance;
    a.reversed = placing.reversed;
    a.side = placing.side;
    if (spec.siding) {
        auto& s = object->add<track::TrackSiding>();
        s.name = spec.name;
        s.length = spec.length;
    } else {
        auto& p = object->add<track::TrackPlatform>();
        p.name = spec.name;
        p.station = spec.station;
        p.length = spec.length;
        p.min_wait = spec.min_wait;
        p.passengers = spec.passengers;
    }
    track::follow_track(*object, pieces());
    world->changed(SceneKey::track_scene());
    world->commit(spec.siding ? tr("Place a siding on the track") : tr("Place a platform on the track"));
    world->choose(std::span(&*key, 1));
    return key;
}

std::string TrackObjectTools::set_span(const ObjectKey& key, const SpanSpec& spec, const std::string& name) {
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* platform = object ? object->get<track::TrackPlatform>() : nullptr;
    auto* siding = object && !platform ? object->get<track::TrackSiding>() : nullptr;
    if (!platform && !siding) return tr("Not a platform or a siding.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    world->touch(key);
    if (platform) {
        platform->name = spec.name;
        platform->station = spec.station;
        platform->length = (std::max)(spec.length, 0.0);
        platform->min_wait = spec.min_wait;
        platform->passengers = spec.passengers;
    } else {
        siding->name = spec.name;
        siding->length = (std::max)(spec.length, 0.0);
    }
    world->changed(key.scene);
    world->commit(name);
    return {};
}

std::vector<glm::dvec3> TrackObjectTools::span_line(const scene::Object& object) {
    std::vector<glm::dvec3> out;
    const auto* a = object.get<track::TrackAttachment>();
    const auto* platform = object.get<track::TrackPlatform>();
    const auto* siding = object.get<track::TrackSiding>();
    if (!a || (!platform && !siding)) return out;
    const double length = platform ? platform->length : siding->length;
    const auto& scene = object.scene();
    const auto pieces_now = pieces();
    const auto at = [&](const track::TrackSpot& spot) -> std::optional<glm::dvec3> {
        const auto* t = scene.find(spot.track);
        const auto line = t ? track::track_path(*t, spot.path, pieces_now) : std::nullopt;
        if (!line || !line->pose) return std::nullopt;
        return line->pose(spot.distance).position;
    };
    track::TrackWalked w{track::spot_of(*a), a->reversed, 0.0};
    if (const auto p = at(w.spot)) out.push_back(*p);
    const int steps = std::clamp(static_cast<int>(std::ceil(length / 5.0)), 1, 400);
    for (int i = 1; i <= steps; ++i) {
        w = track::walk_track(scene, pieces_now, w.spot, w.reversed, length / steps);
        if (const auto p = at(w.spot)) out.push_back(*p);
        if (w.walked + 1e-6 < length / steps) break; // the track ended
    }
    return out;
}

void TrackObjectTools::draw_spans(ImDrawList* list, const ImVec2 pos, const ImVec2 size, const glm::dvec3& eye, const std::vector<ObjectKey>& chosen) {
    auto* s = track_scene();
    if (!s) return;
    const auto revision = frame_.world ? frame_.world->revision() : ~0ull;
    if (revision != span_lines_revision_) {
        span_lines_.clear();
        span_lines_revision_ = revision;
    }
    for (const auto* object : s->ordered()) {
        if (!track::is_track_span_object(*object) || object->parent() || !object->get<track::TrackAttachment>()) continue;
        if (glm::length(object->transform().position - eye) > drawn_within) continue;
        auto it = span_lines_.find(object->id());
        if (it == span_lines_.end()) it = span_lines_.emplace(object->id(), span_line(*object)).first;
        const ObjectKey key{SceneKey::track_scene(), object->id()};
        const bool is_chosen = std::find(chosen.begin(), chosen.end(), key) != chosen.end();
        const ImU32 colour = object->get<track::TrackPlatform>() ? colour_platform : colour_siding;
        std::optional<ImVec2> last;
        for (const auto& p : it->second) {
            const auto now = on_screen(p, pos, size);
            if (now && last) list->AddLine(*last, *now, is_chosen ? colour_chosen : colour, is_chosen ? 5.0f : 3.0f);
            last = now;
        }
        if (is_chosen && !it->second.empty())
            if (const auto start = on_screen(it->second.front(), pos, size)) label_at(list, *start, World::label(*object));
    }
}

void TrackObjectTools::span_window() {
    auto& spec = placing == TrackPlacing::siding ? siding_spec : platform_spec;
    ImGui::SeparatorText(placing == TrackPlacing::siding ? tr("New sidings") : tr("New platforms"));
    text_row(placing == TrackPlacing::siding ? tr("Its name") : tr("The platform's name"), "##span_name", spec.name);
    if (placing == TrackPlacing::platform) text_row(tr("The station"), "##span_station", spec.station);
    double_row(tr("Length the way it faces, m"), "##span_length", spec.length, 10.0, 100.0, "%.0f");
    spec.length = std::clamp(spec.length, 1.0, 10000.0);
    if (placing == TrackPlacing::platform) {
        double wait = spec.min_wait, passengers = spec.passengers;
        if (double_row(tr("Least wait, s"), "##span_wait", wait, 10.0, 60.0, "%.0f")) spec.min_wait = static_cast<std::uint32_t>(std::clamp(wait, 0.0, 36000.0));
        if (double_row(tr("Passengers waiting"), "##span_passengers", passengers, 1.0, 10.0, "%.0f"))
            spec.passengers = static_cast<std::uint32_t>(std::clamp(passengers, 0.0, 10000.0));
    }
    ui::wrapped_hint(placing == TrackPlacing::siding
                         ? tr("A click on the track places its first end; it runs the given metres the way the trains that see it on their "
                              "chosen side run (F turns it round). The build writes its two ends as the route's SidingItems, on one track node.")
                         : tr("A click on the track places its first end; it runs the given metres the way the trains that see it on their "
                              "chosen side run (F turns it round). The build writes its two ends as the route's PlatformItems, on one track node."));
}

void TrackObjectTools::span_chosen_ui(const ObjectKey& key, scene::Object& object) {
    auto spec = span_spec(key);
    if (!spec) return;
    ImGui::SeparatorText(spec->siding ? tr("The siding") : tr("The platform"));
    bool changed = text_row(spec->siding ? tr("Its name") : tr("The platform's name"), "##chosen_span_name", spec->name);
    if (!spec->siding) changed = text_row(tr("The station"), "##chosen_span_station", spec->station) || changed;
    changed = number_row(tr("Length the way it faces, m"), "##chosen_span_length", spec->length, 10.0, 100.0, "%.1f", 0.0, 10000.0) || changed;
    if (!spec->siding) {
        double wait = spec->min_wait, passengers = spec->passengers;
        if (number_row(tr("Least wait, s"), "##chosen_span_wait", wait, 10.0, 60.0, "%.0f", 0.0, 36000.0)) {
            spec->min_wait = static_cast<std::uint32_t>(wait);
            changed = true;
        }
        if (number_row(tr("Passengers waiting"), "##chosen_span_passengers", passengers, 1.0, 10.0, "%.0f", 0.0, 10000.0)) {
            spec->passengers = static_cast<std::uint32_t>(passengers);
            changed = true;
        }
    }
    if (changed) {
        const auto error = set_span(key, *spec, spec->siding ? tr("Change a siding") : tr("Change a platform"));
        if (!error.empty()) last_result_ = error;
        return;
    }
    const auto* platform = object.get<track::TrackPlatform>();
    const auto* siding = object.get<track::TrackSiding>();
    const auto first = platform ? platform->first_item : siding->first_item;
    const auto last = platform ? platform->last_item : siding->last_item;
    const auto number = [](const std::optional<std::uint32_t>& n) { return n ? std::to_string(*n) : std::string(tr("(the build gives one)")); };
    ui::wrapped_text(trf("Its ends' items: %s (first), %s (last)", number(first).c_str(), number(last).c_str()).c_str());
    if (platform ? platform->kept : siding->kept)
        ui::wrapped_hint(tr("Kept as the route's TDB has it: the converter could not put it on the scene's track (or its ends were not one pair)."));
    ui::wrapped_hint(tr("Drag it along the track; Tab and F turn it round with its trains; its last end stays on the first end's track node."));
}

// Level crossings

std::optional<ObjectKey> TrackObjectTools::place_crossing(const std::string& model, const SignalPlacing& placing, const double abreast,
                                                          const std::string& name, std::string& error) {
    auto* world = frame_.world;
    if (!world || !world->active() || !track_scene()) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    if (model.empty()) {
        error = tr("Choose the level crossing's model in the Track objects window.");
        return std::nullopt;
    }
    const track::TrackLevelCrossing* sample = nullptr;
    for (const auto& t : crossing_templates())
        if (lower(t.model) == lower(model))
            if (const auto* o = track_scene()->find(t.sample)) sample = o->get<track::TrackLevelCrossing>();
    const auto key = world->make_object(SceneKey::track_scene(), name.empty() ? trf("Level crossing %s", file_name(model).c_str()) : name);
    auto* object = key ? world->find(*key) : nullptr;
    if (!object) {
        error = tr("The track scene did not take a new object.");
        world->cancel();
        return std::nullopt;
    }
    object->add<scene::Model>().file.path = model;
    auto& a = object->add<track::TrackAttachment>();
    a.track = reflect::ObjectRef{placing.at.track};
    a.path = placing.at.path;
    a.distance = placing.at.distance;
    a.reversed = placing.reversed;
    a.side = placing.side;
    auto& c = object->add<track::TrackLevelCrossing>();
    if (sample) {
        c.parameters = sample->parameters;
        c.crash_probability = sample->crash_probability;
        c.flags = sample->flags;
        c.timing = sample->timing;
        c.static_flags = sample->static_flags;
        c.collide_flags = sample->collide_flags;
    }
    for (const auto& item : items_abreast(track::spot_of(a), abreast))
        c.items.push_back({.track = item.track, .path = item.path, .distance = item.distance});
    c.tracks = static_cast<std::uint32_t>(c.items.size());
    track::follow_track(*object, pieces());
    world->changed(SceneKey::track_scene());
    world->commit(tr("Place a level crossing on the track"));
    world->choose(std::span(&*key, 1));
    return key;
}

std::string TrackObjectTools::set_crossing(const ObjectKey& key, const std::function<void(track::TrackLevelCrossing&)>& edit, const std::string& name) {
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* c = object ? object->get<track::TrackLevelCrossing>() : nullptr;
    if (!c) return tr("Not a level crossing.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    world->touch(key);
    edit(*c);
    world->changed(key.scene);
    world->commit(name);
    return {};
}

std::string TrackObjectTools::crossing_items_again(const ObjectKey& key, const double abreast, const std::string& name) {
    auto* object = frame_.world ? frame_.world->find(key) : nullptr;
    const auto* a = object ? object->get<track::TrackAttachment>() : nullptr;
    if (!a) return tr("Not on the track.");
    const auto spot = track::spot_of(*a);
    return set_crossing(
        key,
        [&](track::TrackLevelCrossing& c) {
            // The numbers kept on the tracks it stays on.
            std::map<std::pair<scene::ObjectId, std::uint32_t>, std::optional<std::uint32_t>> numbers;
            for (const auto& item : c.items)
                if (item.item) numbers.emplace(std::pair{item.track.id, item.path}, item.item);
            c.items.clear();
            for (const auto& item : items_abreast(spot, abreast)) {
                track::LevelCrossingItem own{.track = item.track, .path = item.path, .distance = item.distance};
                if (const auto it = numbers.find({item.track.id, item.path}); it != numbers.end()) own.item = it->second;
                c.items.push_back(own);
            }
            c.tracks = static_cast<std::uint32_t>(c.items.size());
        },
        name);
}

void TrackObjectTools::crossing_window() {
    const auto& templates = crossing_templates();
    ImGui::SeparatorText(tr("New level crossings"));
    ui::wrapped_text(tr("The model (the track scene's level crossings; a new one copies their timing):"));
    if (templates.empty()) {
        ui::wrapped_hint(tr("The track scene has no level crossings to copy: convert the route's (they come with its track) or take any model below."));
    } else if (ImGui::BeginChild("##crossing_models", {0.0f, 110.0f}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        for (const auto& t : templates)
            if (ImGui::Selectable(trf("%s: %zu", file_name(t.model).c_str(), t.count).c_str(), lower(t.model) == lower(crossing_model))) crossing_model = t.model;
    }
    if (!templates.empty()) ImGui::EndChild();
    ui::wrapped_text(tr("Or another model: drag one here from the Assets window, or type its file:"));
    {
        char buffer[260];
        std::snprintf(buffer, sizeof buffer, "%s", crossing_model.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##crossing_model", tr("a model's file in the route"), buffer, sizeof buffer)) crossing_model = buffer;
        if (ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET"))
                crossing_model.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            ImGui::EndDragDropTarget();
        }
    }
    ui::wrapped_text(crossing_model.empty() ? tr("No model chosen.") : trf("Chosen: %s", crossing_model.c_str()).c_str());
    double_row(tr("Its items also on the tracks within, m (0: its own track alone)"), "##crossing_abreast", crossing_abreast, 1.0, 5.0, "%.1f");
    crossing_abreast = std::clamp(crossing_abreast, 0.0, 50.0);
    ui::wrapped_hint(tr("A click on the track places it there, an item on that track and on each track within the given metres (the trains "
                        "on them close it). Its road items (the road database's) are not made: road traffic does not stop at a new one."));
}

void TrackObjectTools::crossing_chosen_ui(const ObjectKey& key, scene::Object& object) {
    const auto* c = object.get<track::TrackLevelCrossing>();
    if (!c) return;
    ImGui::SeparatorText(tr("The level crossing"));
    auto parameters = c->parameters;
    auto timing = c->timing;
    bool changed = false;
    double time = parameters[0], distance = parameters[1];
    if (number_row(tr("Closed this long before a train, s"), "##crossing_time", time, 1.0, 10.0, "%.0f", 0.0, 600.0)) {
        parameters[0] = static_cast<float>(time);
        changed = true;
    }
    if (number_row(tr("Closed with a train this near, m"), "##crossing_distance", distance, 1.0, 10.0, "%.0f", 0.0, 5000.0)) {
        parameters[1] = static_cast<float>(distance);
        changed = true;
    }
    double anim = timing[2];
    if (number_row(tr("The gates' animation, s"), "##crossing_anim", anim, 0.5, 1.0, "%.1f", 0.0, 60.0)) {
        timing[2] = static_cast<float>(anim);
        changed = true;
    }
    if (changed) {
        const auto error = set_crossing(
            key,
            [&](track::TrackLevelCrossing& own) {
                own.parameters = parameters;
                own.timing = timing;
            },
            tr("Change a level crossing"));
        if (!error.empty()) last_result_ = error;
        return;
    }
    ui::wrapped_text(trf("Its items: %zu; road items: %zu (the road database's, kept as they are)", c->items.size(), c->road_items.size()).c_str());
    for (std::size_t i = 0; i < c->items.size(); ++i) {
        const auto& item = c->items[i];
        const auto* t = object.scene().find(item.track.id);
        const std::string line = item.kept ? trf("item %s: kept as the route's TDB has it", item.item ? std::to_string(*item.item).c_str() : "?")
                                           : trf("%s, path %u, %.1f m; item %s", t ? World::label(*t).c_str() : tr("(its track is gone)"), item.path,
                                                 item.distance, item.item ? std::to_string(*item.item).c_str() : tr("(the build gives one)"));
        ui::wrapped_text(line.c_str());
    }
    double_row(tr("Tracks within, m"), "##crossing_again_abreast", crossing_abreast, 1.0, 5.0, "%.1f");
    crossing_abreast = std::clamp(crossing_abreast, 0.0, 50.0);
    if (ImGui::Button(tr("Its items made again on these tracks"))) {
        const auto error = crossing_items_again(key, crossing_abreast, tr("Make a level crossing's items again"));
        last_result_ = error.empty() ? trf("Its items: %zu.", object.get<track::TrackLevelCrossing>() ? object.get<track::TrackLevelCrossing>()->items.size() : 0)
                                     : error;
    }
}

// MCP

void TrackObjectTools::add_span_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this]() -> std::optional<mcp::ToolResult> {
        if (!frame_.world || !frame_.world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (frame_.world->stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto place_from = [](const json5::Value* value) -> std::optional<glm::dvec3> {
        if (!value || !value->is_object()) return std::nullopt;
        for (const char* needed : {"tile_x", "tile_z", "x", "z"})
            if (const auto* v = value->find(needed); !v || !v->is_number()) return std::nullopt;
        formats::RoutePosition place{static_cast<std::int32_t>(number_of(value->find("tile_x"), 0)),
                                     static_cast<std::int32_t>(number_of(value->find("tile_z"), 0)), number_of(value->find("x"), 0), 0.0,
                                     number_of(value->find("z"), 0)};
        return route_metres(place);
    };
    const auto object_key = [this](const json5::Value& args) -> std::optional<ObjectKey> {
        const auto* id = args.find("id");
        if (!id || !id->is_number()) return std::nullopt;
        const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(id->number)};
        return frame_.world && frame_.world->find(key) ? std::optional{key} : std::nullopt;
    };
    const auto describe = [this](const ObjectKey& key) {
        const auto* object = frame_.world->find(key);
        if (!object) return mcp::null_value();
        std::vector<std::pair<std::string, json5::Value>> members{{"id", mcp::number_value(static_cast<double>(key.id))},
                                                                  {"name", mcp::string_value(object->name)},
                                                                  {"place", place_value(object->transform().position)}};
        if (const auto* a = object->get<track::TrackAttachment>()) members.emplace_back("attachment", reflect::to_json5(*a));
        if (const auto* p = object->get<track::TrackPlatform>()) members.emplace_back("platform", reflect::to_json5(*p));
        if (const auto* s = object->get<track::TrackSiding>()) members.emplace_back("siding", reflect::to_json5(*s));
        if (const auto* c = object->get<track::TrackLevelCrossing>()) members.emplace_back("level_crossing", reflect::to_json5(*c));
        if (const auto* model = object->get<scene::Model>()) members.emplace_back("model", mcp::string_value(model->file.path));
        return mcp::object_value(std::move(members));
    };
    const auto result = [](json5::Value value) { return mcp::text_result(json5::write(value, {.strict = true})); };
    const auto place_schema = typed_schema("object", "A route place {tile_x, tile_z, x, z}: x metres east and z north of the tile's centre.");
    const auto id_schema = typed_schema("integer", "The object's id in the track scene.");
    const auto spec_from = [](const json5::Value& args, SpanSpec spec) {
        spec.name = string_of(args.find("name"), spec.name);
        spec.station = string_of(args.find("station"), spec.station);
        spec.length = std::clamp(number_of(args.find("length"), spec.length), 0.0, 10000.0);
        spec.min_wait = static_cast<std::uint32_t>(std::clamp(number_of(args.find("min_wait"), spec.min_wait), 0.0, 36000.0));
        spec.passengers = static_cast<std::uint32_t>(std::clamp(number_of(args.find("passengers"), spec.passengers), 0.0, 10000.0));
        return spec;
    };
    // The placing at a place: on its side, `reversed` given or by the side.
    const auto placing_from = [this, place_from](const json5::Value& args) -> std::optional<SignalPlacing> {
        const auto at = place_from(args.find("place"));
        if (!at) return std::nullopt;
        const auto saved_stand = stand;
        if (const auto* v = args.find("stand"); v && v->is_string()) stand = v->string == "left" ? track::TrackSide::left : track::TrackSide::right;
        auto placing_now = placing_at(*at, std::clamp(number_of(args.find("reach"), 25.0), 0.1, 500.0));
        stand = saved_stand;
        if (placing_now) {
            placing_now->sideways = 0.0;
            if (const auto* v = args.find("reversed"); v && v->is_boolean()) placing_now->reversed = v->boolean;
        }
        return placing_now;
    };

    endpoint.add_tool({
        .name = "track_place_platform",
        .title = "Place a platform or a siding on the track",
        .description = "A platform or a siding placed on the track nearest a place (one step of the undo; docs/editor.md stage 5, part 4): "
                       "its first end there, its last `length` metres on the way it faces (the trains that see it on their `stand` side, "
                       "or `reversed`); `kind` platform (default) or siding; `name` (PlatformName / SidingName), a platform's `station`, "
                       "`min_wait` (s) and `passengers`. The build writes its ends as two TDB items naming each other. Answers the object.",
        .input_schema = object_schema({{"place", place_schema},
                                       {"kind", mcp::enum_schema({"platform", "siding"}, "What it is.")},
                                       {"name", typed_schema("string", "Its name.")},
                                       {"station", typed_schema("string", "A platform's station.")},
                                       {"length", typed_schema("number", "Metres from its first end the way it faces (200 default).")},
                                       {"min_wait", typed_schema("number", "A platform's least wait, s (180 default).")},
                                       {"passengers", typed_schema("number", "A platform's passengers waiting (20 default).")},
                                       {"stand", mcp::enum_schema({"right", "left"}, "The side of its trains the place is on.")},
                                       {"reversed", typed_schema("boolean", "Facing against the path (instead of by the side).")},
                                       {"reach", typed_schema("number", "The track found within these metres (25 default).")}},
                                      {"place"}),
        .changes = true,
        .call =
            [this, off, placing_from, describe, result, spec_from](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto placing_now = placing_from(args);
                if (!placing_now) return reply(mcp::text_result("place: {tile_x, tile_z, x, z} needed, with track there", true));
                SpanSpec spec;
                spec.siding = string_of(args.find("kind")) == "siding";
                spec = spec_from(args, spec);
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                const auto key = place_span(*placing_now, spec, {}, error);
                frame_.world->set_step_prefix({});
                if (!key) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });

    endpoint.add_tool({
        .name = "track_platform",
        .title = "Change a platform or a siding",
        .description = "A platform or a siding on the track changed (one step of the undo; docs/editor.md stage 5, part 4): `name`, "
                       "`station`, `length`, `min_wait`, `passengers` as track_place_platform's (a siding's name and length only). "
                       "Answers the object.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"name", typed_schema("string", "Its name.")},
                                       {"station", typed_schema("string", "A platform's station.")},
                                       {"length", typed_schema("number", "Metres the way it faces.")},
                                       {"min_wait", typed_schema("number", "A platform's least wait, s.")},
                                       {"passengers", typed_schema("number", "A platform's passengers waiting.")}},
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, object_key, describe, result, spec_from](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = object_key(args);
                const auto spec = key ? span_spec(*key) : std::nullopt;
                if (!spec) return reply(mcp::text_result("id: not a platform or siding of the track scene", true));
                frame_.world->set_step_prefix("MCP: ");
                const auto error = set_span(*key, spec_from(args, *spec), spec->siding ? tr("Change a siding") : tr("Change a platform"));
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });

    endpoint.add_tool({
        .name = "track_level_crossing_models",
        .title = "The level crossing models",
        .description = "The track scene's level crossing models (docs/editor.md stage 5, part 4) a new crossing copies its timing from: each "
                       "model and how many crossings use it.",
        .input_schema = object_schema({}),
        .call =
            [this, result](const json5::Value&, const mcp::Reply& reply) {
                std::vector<json5::Value> list;
                for (const auto& t : crossing_templates())
                    list.push_back(mcp::object_value({{"model", mcp::string_value(t.model)}, {"count", mcp::number_value(static_cast<double>(t.count))}}));
                reply(result(mcp::object_value({{"models", mcp::array_value(std::move(list))}})));
            },
    });

    endpoint.add_tool({
        .name = "track_place_level_crossing",
        .title = "Place a level crossing on the track",
        .description = "A level crossing placed on the track nearest a place (one step of the undo; docs/editor.md stage 5, part 4): `model` "
                       "(track_level_crossing_models' copies its timing), an item on that track and on each track within `abreast` metres "
                       "(10 default); no road items. Answers the object.",
        .input_schema = object_schema({{"model", typed_schema("string", "The crossing's model.")},
                                       {"place", place_schema},
                                       {"abreast", typed_schema("number", "Items also on the tracks within these metres (10 default).")},
                                       {"reversed", typed_schema("boolean", "Facing against the path.")},
                                       {"reach", typed_schema("number", "The track found within these metres (25 default).")},
                                       {"name", typed_schema("string", "Its name.")}},
                                      {"model", "place"}),
        .changes = true,
        .call =
            [this, off, placing_from, describe, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto placing_now = placing_from(args);
                if (!placing_now) return reply(mcp::text_result("place: {tile_x, tile_z, x, z} needed, with track there", true));
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                const auto key = place_crossing(string_of(args.find("model")), *placing_now, std::clamp(number_of(args.find("abreast"), 10.0), 0.0, 50.0),
                                                string_of(args.find("name")), error);
                frame_.world->set_step_prefix({});
                if (!key) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });

    endpoint.add_tool({
        .name = "track_level_crossing",
        .title = "Change a level crossing",
        .description = "A level crossing on the track changed (one step of the undo; docs/editor.md stage 5, part 4): `close_time` (s) and "
                       "`close_distance` (m) of its LevelCrParameters, `animation` (s, the gates'); `abreast` (metres) makes its items "
                       "again on its track and those that near (the numbers kept on the tracks it stays on). Answers the object.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"close_time", typed_schema("number", "Closed this long before a train, s.")},
                                       {"close_distance", typed_schema("number", "Closed with a train this near, m.")},
                                       {"animation", typed_schema("number", "The gates' animation, s.")},
                                       {"abreast", typed_schema("number", "Its items made again on the tracks within these metres.")}},
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, object_key, describe, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = object_key(args);
                const auto* object = key ? frame_.world->find(*key) : nullptr;
                if (!object || !object->get<track::TrackLevelCrossing>()) return reply(mcp::text_result("id: not a level crossing of the track scene", true));
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                if (const auto* v = args.find("abreast"); v && v->is_number())
                    error = crossing_items_again(*key, std::clamp(v->number, 0.0, 50.0), tr("Make a level crossing's items again"));
                if (error.empty() && (args.find("close_time") || args.find("close_distance") || args.find("animation")))
                    error = set_crossing(
                        *key,
                        [&](track::TrackLevelCrossing& c) {
                            c.parameters[0] = static_cast<float>(std::clamp(number_of(args.find("close_time"), c.parameters[0]), 0.0, 600.0));
                            c.parameters[1] = static_cast<float>(std::clamp(number_of(args.find("close_distance"), c.parameters[1]), 0.0, 5000.0));
                            c.timing[2] = static_cast<float>(std::clamp(number_of(args.find("animation"), c.timing[2]), 0.0, 60.0));
                        },
                        tr("Change a level crossing"));
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });
}

} // namespace openrts::editor
