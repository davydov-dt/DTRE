// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The Track objects tool's speed posts and kilometre post generators
// (docs/editor.md stage 5, part 3): placed by a click on the track, the
// chosen one's values and items, the generator's settings and its posts
// made again; their MCP tools.

#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace openrts::editor {

using ui::tr;
using ui::trf;
using namespace objects_common;

namespace {

constexpr std::uint32_t trains_mask = track::speed_post_trains_mask;
constexpr std::uint32_t mph_flag = 0x100u;

[[nodiscard]] const char* kind_text(const track::SpeedPostKind kind) {
    switch (kind) {
    case track::SpeedPostKind::limit: return "a speed limit";
    case track::SpeedPostKind::end: return "the limit's end";
    case track::SpeedPostKind::warning: return "a warning board";
    case track::SpeedPostKind::post: return "a kilometre post";
    }
    return "a speed limit";
}

[[nodiscard]] const char* kind_word(const track::SpeedPostKind kind) {
    switch (kind) {
    case track::SpeedPostKind::limit: return "limit";
    case track::SpeedPostKind::end: return "end";
    case track::SpeedPostKind::warning: return "warning";
    case track::SpeedPostKind::post: return "post";
    }
    return "limit";
}

[[nodiscard]] std::optional<track::SpeedPostKind> kind_of_word(const std::string& word) {
    for (const auto kind : {track::SpeedPostKind::limit, track::SpeedPostKind::end, track::SpeedPostKind::warning, track::SpeedPostKind::post})
        if (word == kind_word(kind)) return kind;
    return std::nullopt;
}

[[nodiscard]] const char* trains_word(const std::uint32_t trains) {
    switch (trains & trains_mask) {
    case 0x20u: return "passenger";
    case 0x40u: return "freight";
    default: return "both";
    }
}

[[nodiscard]] const char* trains_text(const std::uint32_t trains) {
    switch (trains & trains_mask) {
    case 0x20u: return tr("passenger trains");
    case 0x40u: return tr("freight trains");
    default: return tr("all trains");
    }
}

[[nodiscard]] std::uint32_t trains_of_word(const std::string& word, const std::uint32_t otherwise) {
    if (word == "passenger") return 0x20u;
    if (word == "freight") return 0x40u;
    if (word == "both") return 0x80u;
    return otherwise;
}

// A post's flags: the template's when it is of that kind (its own bits
// kept), the kind's; a limit's and a warning's mph as asked.
[[nodiscard]] std::uint32_t flags_for(const SpeedPostSpec& spec, const track::TrackSpeedPost* sample, std::uint32_t base) {
    if (sample && track::speed_post_kind(sample->flags) == spec.kind) base = sample->flags;
    else if (track::speed_post_kind(base) != spec.kind) base &= ~(0x18u | mph_flag);
    base = track::speed_post_flags(base & ~trains_mask, spec.kind);
    if (spec.kind == track::SpeedPostKind::limit || spec.kind == track::SpeedPostKind::warning) base = spec.mph ? base | mph_flag : base & ~mph_flag;
    return base;
}

// A generator's kilometre post (its pickets: a model, or a numbered post
// with no items).
[[nodiscard]] bool is_generated_post(const scene::Object& object) {
    const auto* post = object.get<track::TrackSpeedPost>();
    return post && !post->items.empty();
}

// A kilometre post's sides (two-sided: its trains see its number, the
// others the next); another kind's none.
void set_sides(track::TrackSpeedPost& post, const SpeedPostSpec& spec) {
    if (spec.kind == track::SpeedPostKind::post && spec.two_sided) {
        post.front_number = spec.number;
        post.back_number = std::floor(spec.number + 1e-3f) + 1.0f;
    } else {
        post.front_number.reset();
        post.back_number.reset();
    }
}

[[nodiscard]] std::string post_title(const SpeedPostSpec& spec) {
    switch (spec.kind) {
    case track::SpeedPostKind::limit: return trf("Speed %.0f", spec.speed);
    case track::SpeedPostKind::end: return tr("End of the limit");
    case track::SpeedPostKind::warning: return trf("Warning %.0f", spec.speed);
    case track::SpeedPostKind::post: return trf("km %g", spec.number);
    }
    return {};
}

} // namespace

// The templates

const std::vector<SpeedPostTemplate>& TrackObjectTools::speed_post_templates() {
    const auto revision = frame_.world ? frame_.world->revision() : ~0ull;
    if (revision == templates_revision_) return templates_;
    templates_revision_ = revision;
    templates_.clear();
    auto* s = track_scene();
    if (!s) return templates_;
    std::map<std::string, SpeedPostTemplate> by_model;
    for (const auto* object : s->ordered()) {
        const auto* post = object->get<track::TrackSpeedPost>();
        const auto* model = object->get<scene::Model>();
        if (!post || !model || model->file.path.empty()) continue;
        auto& t = by_model[lower(model->file.path)];
        if (t.count++ == 0) {
            t.model = model->file.path;
            t.sample = object->id();
        } else if (!post->plates.empty()) {
            // The first with a sign to copy (a new model's posts placed
            // before its plates were set have none).
            const auto* first = s->find(t.sample);
            const auto* sign = first ? first->get<track::TrackSpeedPost>() : nullptr;
            if (!sign || sign->plates.empty()) t.sample = object->id();
        }
        ++t.kinds[static_cast<std::size_t>(track::speed_post_kind(post->flags))];
    }
    for (auto& [_, t] : by_model) templates_.push_back(std::move(t));
    std::stable_sort(templates_.begin(), templates_.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
    return templates_;
}

std::vector<track::SpeedPostItem> TrackObjectTools::items_abreast(const track::TrackSpot& spot, const double abreast) {
    std::vector<track::SpeedPostItem> out;
    out.push_back({.track = reflect::ObjectRef{spot.track}, .path = spot.path, .distance = spot.distance});
    auto* s = track_scene();
    const auto* on = s ? s->find(spot.track) : nullptr;
    const auto line = on ? track::track_path(*on, spot.path, pieces()) : std::nullopt;
    if (!line || !line->pose || abreast <= 0.0) return out;
    for (const auto& found : track::tracks_abreast(index(), {spot.track, spot.path, line->pose(spot.distance).position}, abreast))
        out.push_back({.track = reflect::ObjectRef{found.track}, .path = found.path, .distance = found.distance});
    return out;
}

// Speed posts

std::optional<ObjectKey> TrackObjectTools::place_speed_post(const std::string& model, const SignalPlacing& placing, const SpeedPostSpec& spec,
                                                            const std::string& name, std::string& error) {
    auto* world = frame_.world;
    if (!world || !world->active() || !track_scene()) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    if (model.empty()) {
        error = tr("Choose the speed post's model in the Track objects window.");
        return std::nullopt;
    }
    const track::TrackSpeedPost* sample = nullptr;
    for (const auto& t : speed_post_templates())
        if (lower(t.model) == lower(model))
            if (const auto* o = track_scene()->find(t.sample)) sample = o->get<track::TrackSpeedPost>();
    const auto key = world->make_object(SceneKey::track_scene(), name.empty() ? post_title(spec) : name);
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
    a.sideways = placing.sideways;
    auto& post = object->add<track::TrackSpeedPost>();
    post.flags = flags_for(spec, sample, 0);
    post.speed = spec.speed;
    post.number = spec.number;
    set_sides(post, spec);
    if (sample) {
        post.digit_texture = sample->digit_texture;
        post.plates = sample->plates;
        post.text_size = sample->text_size;
        post.static_flags = sample->static_flags;
        post.collide_flags = sample->collide_flags;
    }
    post.items = items_abreast(track::spot_of(a), spec.abreast);
    for (auto& item : post.items) item.trains = spec.trains & trains_mask;
    track::follow_track(*object, pieces());
    world->changed(SceneKey::track_scene());
    world->commit(tr("Place a speed post on the track"));
    world->choose(std::span(&*key, 1));
    return key;
}

std::optional<SpeedPostSpec> TrackObjectTools::speed_post_spec(const ObjectKey& key) {
    const auto* object = frame_.world ? frame_.world->find(key) : nullptr;
    const auto* post = object ? object->get<track::TrackSpeedPost>() : nullptr;
    if (!post) return std::nullopt;
    SpeedPostSpec spec;
    spec.kind = track::speed_post_kind(post->flags);
    spec.speed = post->speed;
    spec.number = post->number;
    spec.two_sided = post->back_number.has_value();
    spec.mph = (post->flags & mph_flag) != 0;
    spec.trains = post->items.empty() || (post->items.front().trains & trains_mask) == 0 ? 0x80u : post->items.front().trains & trains_mask;
    return spec;
}

std::string TrackObjectTools::set_speed_post(const ObjectKey& key, const SpeedPostSpec& spec, const bool items_again, const std::string& name) {
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* post = object ? object->get<track::TrackSpeedPost>() : nullptr;
    if (!post) return tr("Not a speed post.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    world->touch(key);
    post->flags = flags_for(spec, nullptr, post->flags);
    post->speed = spec.speed;
    post->number = spec.number;
    set_sides(*post, spec);
    if (items_again)
        if (const auto* a = object->get<track::TrackAttachment>()) {
            // The numbers kept on the tracks it stays on.
            std::map<std::pair<scene::ObjectId, std::uint32_t>, std::optional<std::uint32_t>> numbers;
            for (const auto& item : post->items)
                if (item.item) numbers.emplace(std::pair{item.track.id, item.path}, item.item);
            post->items = items_abreast(track::spot_of(*a), spec.abreast);
            for (auto& item : post->items)
                if (const auto it = numbers.find({item.track.id, item.path}); it != numbers.end()) item.item = it->second;
        }
    for (auto& item : post->items) {
        item.trains = spec.trains & trains_mask;
        item.data.clear(); // its own values: the post's now
    }
    world->changed(key.scene);
    world->commit(name);
    return {};
}

std::string TrackObjectTools::set_speed_post_sign(const ObjectKey& key, const std::optional<std::string>& digit_texture,
                                                  const std::optional<std::vector<track::SpeedPostPlate>>& plates,
                                                  const std::optional<std::array<float, 3>>& text_size, const std::string& name) {
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* post = object ? object->get<track::TrackSpeedPost>() : nullptr;
    if (!post) return tr("Not a speed post.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    world->touch(key);
    if (digit_texture) post->digit_texture = *digit_texture;
    if (plates) post->plates = *plates;
    if (text_size) post->text_size = *text_size;
    world->changed(key.scene);
    world->commit(name);
    return {};
}

// Kilometre post generators

std::string TrackObjectTools::fill_chainage(scene::Object& generator, track::ChainageMade& made) {
    auto* world = frame_.world;
    auto& scene = generator.scene();
    // The old posts' item numbers: kept by a new post of the same number on the same track.
    std::map<std::tuple<long long, scene::ObjectId, std::uint32_t>, std::uint32_t> numbers;
    for (auto* old : track::generated_by(scene, generator.id())) {
        if (const auto* post = old->get<track::TrackSpeedPost>())
            for (const auto& item : post->items)
                if (item.item) numbers.emplace(std::tuple{std::llround(post->number * 1000.0f), item.track.id, item.path}, *item.item);
        const ObjectKey key{SceneKey::track_scene(), old->id()};
        world->touch_tree(key);
        scene.destroy(*old);
        ++made.removed;
    }
    const auto* g = generator.get<track::TrackChainage>();
    if (!g) return tr("Not a kilometre post generator.");
    if (g->post_model.empty()) return tr("No model for the kilometre posts: choose one of the speed post models in the Track objects window.");
    const auto marks = track::chainage_marks(generator, pieces());
    for (const auto& mark : marks) {
        const auto key = world->make_object(SceneKey::track_scene(), track::mark_name(mark));
        auto* object = key ? world->find(*key) : nullptr;
        if (!object) continue;
        track::make_mark(*object, generator, mark, pieces());
        if (auto* post = object->get<track::TrackSpeedPost>(); post && mark.post) {
            ++made.posts;
            for (auto& item : post->items)
                if (const auto it = numbers.find({std::llround(post->number * 1000.0f), item.track.id, item.path}); it != numbers.end()) item.item = it->second;
        } else {
            ++made.pickets;
        }
    }
    if (!marks.empty()) made.covered = marks.back().chainage - g->start * 1000.0;
    world->changed(SceneKey::track_scene());
    return {};
}

std::optional<ObjectKey> TrackObjectTools::place_chainage(const SignalPlacing& placing, const std::string& name, std::string& error) {
    auto* world = frame_.world;
    if (!world || !world->active() || !track_scene()) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    if (post_model.empty()) {
        error = tr("No model for the kilometre posts: choose one of the speed post models in the Track objects window.");
        return std::nullopt;
    }
    const auto* sample = template_post(post_model);
    // No pickets' model chosen: the scene's most used one with plates
    // (none: no pickets, the Problems list says so).
    const auto pickets = picket_model.empty() && chainage_pickets > 0.0 ? default_picket_model() : picket_model;
    const auto* picket_sample = pickets.empty() ? nullptr : template_post(pickets);
    const auto key = world->make_object(SceneKey::track_scene(), name.empty() ? trf("Kilometre posts from %.3f km", chainage_start) : name);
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
    auto& g = object->add<track::TrackChainage>();
    g.number = chainage_next_km ? track::ChainageNumber::next_km : track::ChainageNumber::at_post;
    g.start = chainage_start;
    g.length = chainage_length;
    g.post_every = chainage_posts;
    g.picket_every = chainage_pickets;
    g.post_model = post_model;
    g.picket_model = pickets;
    g.side = placing.side;
    g.sideways = placing.sideways;
    g.abreast = chainage_abreast;
    if (sample) {
        g.digit_texture = sample->digit_texture;
        g.plates = sample->plates;
        g.text_size = sample->text_size;
        if (track::speed_post_kind(sample->flags) == track::SpeedPostKind::post) g.flags = sample->flags | (post.trains & trains_mask);
    }
    // Pickets of a speed post's model: numbered on their plates.
    if (picket_sample) {
        g.picket_digit_texture = picket_sample->digit_texture;
        g.picket_plates = picket_sample->plates;
        g.picket_text_size = picket_sample->text_size;
    }
    track::follow_track(*object, pieces());
    track::ChainageMade made;
    error = fill_chainage(*object, made);
    world->commit(tr("Place a kilometre post generator"));
    world->choose(std::span(&*key, 1));
    if (error.empty()) last_result_ = trf("Made %zu kilometre posts and %zu pickets along %.0f m.", made.posts, made.pickets, made.covered);
    return key;
}

const track::TrackSpeedPost* TrackObjectTools::template_post(const std::string& model) {
    const auto* scene = track_scene();
    if (!scene || model.empty()) return nullptr;
    for (const auto& t : speed_post_templates())
        if (lower(t.model) == lower(model))
            if (const auto* o = scene->find(t.sample)) return o->get<track::TrackSpeedPost>();
    return nullptr;
}

std::string TrackObjectTools::default_picket_model() {
    const auto* scene = track_scene();
    if (!scene) return {};
    const auto with_plates = [&](const SpeedPostTemplate& t) {
        const auto* o = scene->find(t.sample);
        const auto* p = o ? o->get<track::TrackSpeedPost>() : nullptr;
        return p && !p->plates.empty() && !p->digit_texture.empty();
    };
    // Most used first (speed_post_templates' order); kilometre posts' models
    // before the others'.
    for (const auto& t : speed_post_templates())
        if (t.kinds[static_cast<std::size_t>(track::SpeedPostKind::post)] > 0 && with_plates(t)) return t.model;
    for (const auto& t : speed_post_templates())
        if (with_plates(t)) return t.model;
    return {};
}

std::string TrackObjectTools::set_chainage_model(const ObjectKey& key, const std::string& model, const bool pickets) {
    auto* object = frame_.world ? frame_.world->find(key) : nullptr;
    if (!object || !object->get<track::TrackChainage>()) return tr("Not a kilometre post generator.");
    const auto* sample = template_post(model);
    if (pickets) {
        // A speed post's model: its plates numbered; another: the model alone.
        std::string digits;
        std::vector<track::SpeedPostPlate> plates;
        std::array<float, 3> size{};
        if (sample) {
            digits = sample->digit_texture;
            plates = sample->plates;
            size = sample->text_size;
        }
        return edit_chainage(
            key,
            [&](track::TrackChainage& c) {
                c.picket_model = model;
                c.picket_digit_texture = digits;
                c.picket_plates = plates;
                c.picket_text_size = size;
            },
            tr("Change the kilometre posts"));
    }
    std::string digits;
    std::vector<track::SpeedPostPlate> plates;
    std::array<float, 3> size{};
    if (sample) {
        digits = sample->digit_texture;
        plates = sample->plates;
        size = sample->text_size;
    }
    return edit_chainage(
        key,
        [&](track::TrackChainage& c) {
            c.post_model = model;
            // Another model's plates are not known: the old ones kept.
            if (sample) {
                c.digit_texture = digits;
                c.plates = plates;
                c.text_size = size;
            }
        },
        tr("Change the kilometre posts"));
}

std::string TrackObjectTools::edit_chainage(const ObjectKey& key, const std::function<void(track::TrackChainage&)>& edit, const std::string& name) {
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* g = object ? object->get<track::TrackChainage>() : nullptr;
    if (!g) return tr("Not a kilometre post generator.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    world->touch(key);
    edit(*g);
    track::ChainageMade made;
    auto error = fill_chainage(*object, made);
    world->changed(key.scene);
    world->commit(name);
    if (error.empty()) last_result_ = trf("Made %zu kilometre posts and %zu pickets along %.0f m.", made.posts, made.pickets, made.covered);
    return error;
}

track::ChainageMade TrackObjectTools::remake_chainage(const ObjectKey& key, const bool remove_only, const std::string& name) {
    track::ChainageMade made;
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    if (!object || !object->get<track::TrackChainage>()) {
        made.error = tr("Not a kilometre post generator.");
        return made;
    }
    world->touch(key);
    if (remove_only) {
        for (auto* old : track::generated_by(object->scene(), object->id())) {
            world->touch_tree({SceneKey::track_scene(), old->id()});
            object->scene().destroy(*old);
            ++made.removed;
        }
        world->changed(key.scene);
    } else {
        made.error = fill_chainage(*object, made);
    }
    world->commit(name);
    return made;
}

// The window

void TrackObjectTools::speed_post_window() {
    const auto& templates = speed_post_templates();
    ImGui::SeparatorText(placing == TrackPlacing::speed_post ? tr("New speed posts") : tr("New kilometre post generators"));
    ui::wrapped_text(tr("The model (the track scene's speed posts; a new one copies their plates and digits):"));
    if (templates.empty()) {
        ui::wrapped_hint(tr("No speed posts to copy: convert the route's first."));
    } else if (ImGui::BeginChild("##speed_post_models", {0.0f, 130.0f}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        for (const auto& t : templates) {
            const std::string line = trf("%s: %zu (limits %zu, ends %zu, warnings %zu, kilometre posts %zu)", file_name(t.model).c_str(), t.count, t.kinds[0],
                                         t.kinds[1], t.kinds[2], t.kinds[3]);
            if (ImGui::Selectable(line.c_str(), lower(t.model) == lower(post_model))) post_model = t.model;
        }
    }
    if (!templates.empty()) ImGui::EndChild();
    ui::wrapped_text(tr("Or another model: drag one here from the Assets window, or type its file:"));
    model_field("##post_model_other", tr("a model's file in the route"), post_model);
    ui::wrapped_text(post_model.empty() ? tr("No model chosen.") : trf("Chosen: %s", post_model.c_str()).c_str());
    if (placing == TrackPlacing::speed_post) {
        ui::wrapped_text(tr("It says:"));
        for (const auto kind : {track::SpeedPostKind::limit, track::SpeedPostKind::end, track::SpeedPostKind::warning, track::SpeedPostKind::post}) {
            if (ImGui::RadioButton(tr(kind_text(kind)), post.kind == kind)) post.kind = kind;
            if (kind != track::SpeedPostKind::post) ui::same_line_for(tr(kind_text(static_cast<track::SpeedPostKind>(static_cast<int>(kind) + 1))));
        }
        if (post.kind == track::SpeedPostKind::limit || post.kind == track::SpeedPostKind::warning) {
            double speed = post.speed;
            if (double_row(post.mph ? tr("Speed, mph") : tr("Speed, km/h"), "##post_speed", speed, 5.0, 10.0, "%.0f"))
                post.speed = static_cast<float>(std::clamp(speed, 0.0, 400.0));
            ui::wrapped_checkbox(tr("In miles per hour"), &post.mph);
        }
        if (post.kind == track::SpeedPostKind::post) {
            double number = post.number;
            if (double_row(tr("Its number (kilometres)"), "##post_number", number, 1.0, 10.0, "%.3f")) post.number = static_cast<float>(number);
            ui::wrapped_checkbox(tr("Two-sided: the trains it faces see its number, the others the next kilometre"), &post.two_sided);
        }
        ui::wrapped_text(tr("For the trains:"));
        for (const std::uint32_t trains : {0x80u, 0x20u, 0x40u}) {
            const char* label = trains_text(trains);
            if (ImGui::RadioButton(label, (post.trains & trains_mask) == trains)) post.trains = trains;
            if (trains != 0x40u) ui::same_line_for(trains_text(trains == 0x80u ? 0x20u : 0x40u));
        }
        double_row(tr("Its items also on the tracks within, m (0: its own track alone)"), "##post_abreast", post.abreast, 1.0, 5.0, "%.1f");
        post.abreast = std::clamp(post.abreast, 0.0, 50.0);
        ui::wrapped_hint(tr("A click on the track places it for the trains of the chosen side."));
        return;
    }
    // A generator.
    double_row(tr("Kilometres at the click"), "##chain_start", chainage_start, 1.0, 10.0, "%.3f");
    double_row(tr("Track covered, m"), "##chain_length", chainage_length, 1000.0, 10000.0, "%.0f");
    double_row(tr("Kilometre posts every, m"), "##chain_posts", chainage_posts, 100.0, 1000.0, "%.0f");
    double_row(tr("Pickets every, m (0: none)"), "##chain_pickets", chainage_pickets, 10.0, 100.0, "%.0f");
    double_row(tr("Their items also on the tracks within, m"), "##chain_abreast", chainage_abreast, 1.0, 5.0, "%.1f");
    chainage_length = std::clamp(chainage_length, 0.0, 2000000.0);
    chainage_posts = std::clamp(chainage_posts, 10.0, 100000.0);
    chainage_pickets = std::clamp(chainage_pickets, 0.0, 100000.0);
    chainage_abreast = std::clamp(chainage_abreast, 0.0, 50.0);
    ui::wrapped_text(tr("A post's number:"));
    if (ImGui::RadioButton(tr("the chainage at the post"), !chainage_next_km)) chainage_next_km = false;
    ui::same_line_for(tr("the next kilometre"));
    if (ImGui::RadioButton(tr("the next kilometre"), chainage_next_km)) chainage_next_km = true;
    ui::wrapped_text(tr("The pickets' model (drag one here from the Assets window, or type its file):"));
    model_field("##chain_picket_model", tr("a model's file in the route"), picket_model);
    if (picket_model.empty()) {
        const auto fallback = default_picket_model();
        ui::wrapped_hint(fallback.empty() ? tr("Empty: no model with plates, so no pickets.")
                                          : trf("Empty: %s, the track scene's most used post model with plates (numbered pickets).",
                                                fallback.c_str())
                                                .c_str());
    }
    ui::wrapped_hint(tr("A click on the track places it: the kilometres grow the way its trains run."));
}

void TrackObjectTools::speed_post_chosen_ui(const ObjectKey& key, scene::Object& object) {
    auto spec = speed_post_spec(key);
    auto* post = object.get<track::TrackSpeedPost>();
    if (!spec || !post) return;
    ImGui::SeparatorText(tr("The speed post"));
    bool changed = false;
    for (const auto kind : {track::SpeedPostKind::limit, track::SpeedPostKind::end, track::SpeedPostKind::warning, track::SpeedPostKind::post}) {
        const std::string label = std::string(tr(kind_text(kind))) + "##chosen_kind" + kind_word(kind);
        if (ImGui::RadioButton(label.c_str(), spec->kind == kind) && spec->kind != kind) {
            spec->kind = kind;
            changed = true;
        }
        if (kind != track::SpeedPostKind::post) ui::same_line_for(tr(kind_text(static_cast<track::SpeedPostKind>(static_cast<int>(kind) + 1))));
    }
    if (spec->kind == track::SpeedPostKind::limit || spec->kind == track::SpeedPostKind::warning) {
        double speed = spec->speed;
        double_row(spec->mph ? tr("Speed, mph") : tr("Speed, km/h"), "##chosen_speed", speed, 5.0, 10.0, "%.0f");
        if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemEdited() && !ImGui::IsItemActive())) {
            spec->speed = static_cast<float>(std::clamp(speed, 0.0, 400.0));
            changed = true;
        }
        if (ui::wrapped_checkbox(tr("In miles per hour"), &spec->mph)) changed = true;
    }
    if (spec->kind == track::SpeedPostKind::post || (post->flags & 0x10u) != 0) {
        double number = spec->number;
        double_row(tr("Its number (kilometres)"), "##chosen_number", number, 1.0, 10.0, "%.3f");
        if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemEdited() && !ImGui::IsItemActive())) {
            spec->number = static_cast<float>(number);
            changed = true;
        }
        if (spec->kind == track::SpeedPostKind::post
            && ui::wrapped_checkbox((std::string(tr("Two-sided: the trains it faces see its number, the others the next kilometre")) + "##chosen_two").c_str(),
                                    &spec->two_sided))
            changed = true;
        if (post->front_number || post->back_number)
            ui::wrapped_text(trf("Its sides show: %.0f to its trains, %.0f to the others", post->front_number.value_or(post->number),
                                 post->back_number.value_or(post->number))
                                 .c_str());
    }
    ui::wrapped_text(tr("For the trains:"));
    for (const std::uint32_t trains : {0x80u, 0x20u, 0x40u}) {
        const std::string label = std::string(trains_text(trains)) + "##chosen_trains"
                                  + std::to_string(trains);
        if (ImGui::RadioButton(label.c_str(), spec->trains == trains) && spec->trains != trains) {
            spec->trains = trains;
            changed = true;
        }
        if (trains != 0x40u) ui::same_line_for(trains_text(trains == 0x80u ? 0x20u : 0x40u));
    }
    if (changed) {
        const auto error = set_speed_post(key, *spec, false, tr("Change a speed post"));
        if (!error.empty()) last_result_ = error;
    }
    ui::wrapped_text(trf("Its items: %zu", post->items.size()).c_str());
    for (std::size_t i = 0; i < post->items.size(); ++i) {
        const auto& item = post->items[i];
        std::string line = trf("%s, %.1f m; for the trains: %s; item %s", World::track_label(object.scene().find(item.track.id), item.path).c_str(), item.distance,
                               trains_text(item.trains), item.item ? std::to_string(*item.item).c_str() : tr("(the build gives one)"));
        if (item.kept) line += std::string("; ") + tr("where the RTS route has it (not on the built track)");
        ui::wrapped_hint(line.c_str());
    }
    double_row(tr("Its items also on the tracks within, m (0: its own track alone)"), "##chosen_abreast", post_abreast_again_, 1.0, 5.0, "%.1f");
    post_abreast_again_ = std::clamp(post_abreast_again_, 0.0, 50.0);
    if (ImGui::Button(tr("Its items made again on these tracks"))) {
        spec->abreast = post_abreast_again_;
        const auto error = set_speed_post(key, *spec, true, tr("Make a speed post's items again"));
        last_result_ = error.empty() ? trf("Its items: %zu", post->items.size()) : error;
    }
}

void TrackObjectTools::chainage_chosen_ui(const ObjectKey& key, scene::Object& object) {
    auto* g = object.get<track::TrackChainage>();
    if (!g) return;
    ImGui::SeparatorText(tr("The kilometre post generator"));
    const auto made = track::generated_by(object.scene(), object.id());
    std::size_t posts = 0;
    for (const auto* o : made) posts += is_generated_post(*o);
    ui::wrapped_text(trf("It made %zu kilometre posts and %zu pickets.", posts, made.size() - posts).c_str());
    // Each setting a step: its posts made again with it.
    const auto number = [&](const char* label, const char* id, double track::TrackChainage::*field, const double step, const double fast, const char* format,
                            const double low, const double high) {
        double value = g->*field;
        double_row(label, id, value, step, fast, format);
        if (!ImGui::IsItemDeactivatedAfterEdit() && !(ImGui::IsItemEdited() && !ImGui::IsItemActive())) return false;
        value = std::clamp(value, low, high);
        const auto error = edit_chainage(key, [&](track::TrackChainage& c) { c.*field = value; }, tr("Change the kilometre posts"));
        if (!error.empty()) last_result_ = error;
        return true;
    };
    using C = track::TrackChainage;
    if (number(tr("Kilometres at its place"), "##g_start", &C::start, 1.0, 10.0, "%.3f", -100000.0, 100000.0)) return;
    if (number(tr("Track covered, m"), "##g_length", &C::length, 1000.0, 10000.0, "%.0f", 0.0, 2000000.0)) return;
    if (number(tr("Kilometre posts every, m"), "##g_posts", &C::post_every, 100.0, 1000.0, "%.0f", 10.0, 100000.0)) return;
    if (number(tr("Pickets every, m (0: none)"), "##g_pickets", &C::picket_every, 10.0, 100.0, "%.0f", 0.0, 100000.0)) return;
    if (number(tr("Their items also on the tracks within, m"), "##g_abreast", &C::abreast, 1.0, 5.0, "%.1f", 0.0, 50.0)) return;
    if (number(tr("From the track's centre line, m"), "##g_sideways", &C::sideways, 0.1, 0.5, "%.2f", 0.0, 50.0)) return;
    {
        const bool next = g->number == track::ChainageNumber::next_km;
        ui::wrapped_text(tr("A post's number:"));
        bool pick = next;
        if (ImGui::RadioButton((std::string(tr("the chainage at the post")) + "##g_number").c_str(), !next)) pick = false;
        ui::same_line_for(tr("the next kilometre"));
        if (ImGui::RadioButton((std::string(tr("the next kilometre")) + "##g_number").c_str(), next)) pick = true;
        if (pick != next) {
            const auto error = edit_chainage(
                key, [&](track::TrackChainage& c) { c.number = pick ? track::ChainageNumber::next_km : track::ChainageNumber::at_post; },
                tr("Change the kilometre posts"));
            if (!error.empty()) last_result_ = error;
            return;
        }
    }
    ui::wrapped_text(trf("The posts' model: %s", g->post_model.empty() ? tr("(none)") : g->post_model.c_str()).c_str());
    if (!post_model.empty() && lower(post_model) != lower(g->post_model)) {
        if (ImGui::Button(trf("Take the chosen model: %s", file_name(post_model).c_str()).c_str())) {
            const auto error = set_chainage_model(key, post_model, false);
            if (!error.empty()) last_result_ = error;
            return;
        }
    }
    {
        std::string model = g->post_model;
        if (model_field("##g_post_model", tr("drag a model here from the Assets window, or type its file"), model) && lower(model) != lower(g->post_model)) {
            const auto error = set_chainage_model(key, model, false);
            if (!error.empty()) last_result_ = error;
            return;
        }
    }
    ui::wrapped_text(trf("The pickets' model: %s", g->picket_model.empty() ? tr("(none: no pickets)") : g->picket_model.c_str()).c_str());
    {
        std::string model = g->picket_model;
        if (model_field("##g_picket_model", tr("drag a model here from the Assets window, or type its file"), model) && lower(model) != lower(g->picket_model)) {
            const auto error = set_chainage_model(key, model, true);
            if (!error.empty()) last_result_ = error;
            return;
        }
    }
    if (ImGui::Button(tr("Make them again"))) {
        const auto result = remake_chainage(key, false, tr("Make the kilometre posts again"));
        last_result_ = result.error.empty() ? trf("Made %zu kilometre posts and %zu pickets along %.0f m.", result.posts, result.pickets, result.covered)
                                            : result.error;
        return;
    }
    ui::same_line_for(tr("Delete what it made"));
    if (ImGui::Button(tr("Delete what it made"))) {
        const auto result = remake_chainage(key, true, tr("Delete the kilometre posts"));
        last_result_ = trf("Deleted %zu.", result.removed);
        return;
    }
    ui::wrapped_hint(tr("Moved along the track, it makes its posts again; their edits are lost."));
}

// MCP

void TrackObjectTools::add_speed_post_tools(mcp::Endpoint& endpoint) {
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
        if (const auto* post = object->get<track::TrackSpeedPost>()) {
            members.emplace_back("kind", mcp::string_value(kind_word(track::speed_post_kind(post->flags))));
            members.emplace_back("speed_post", reflect::to_json5(*post));
        }
        if (const auto* g = object->get<track::TrackChainage>()) {
            members.emplace_back("chainage", reflect::to_json5(*g));
            auto& scene = object->scene();
            std::size_t posts = 0, pickets = 0;
            for (const auto* o : track::generated_by(scene, object->id())) (is_generated_post(*o) ? posts : pickets) += 1;
            members.emplace_back("posts", mcp::number_value(static_cast<double>(posts)));
            members.emplace_back("pickets", mcp::number_value(static_cast<double>(pickets)));
        }
        if (const auto* by = object->get<track::TrackGenerated>()) members.emplace_back("generated_by", mcp::number_value(static_cast<double>(by->by.id)));
        if (const auto* model = object->get<scene::Model>()) members.emplace_back("model", mcp::string_value(model->file.path));
        return mcp::object_value(std::move(members));
    };
    const auto result = [](json5::Value value) { return mcp::text_result(json5::write(value, {.strict = true})); };
    const auto place_schema = typed_schema("object", "A route place {tile_x, tile_z, x, z}: x metres east and z north of the tile's centre.");
    const auto id_schema = typed_schema("integer", "The object's id in the track scene.");
    const auto spec_from = [](const json5::Value& args, SpeedPostSpec spec) {
        if (const auto kind = kind_of_word(string_of(args.find("kind")))) spec.kind = *kind;
        spec.speed = static_cast<float>(std::clamp(number_of(args.find("speed"), spec.speed), 0.0, 400.0));
        spec.number = static_cast<float>(number_of(args.find("number"), spec.number));
        spec.mph = bool_of(args.find("mph"), spec.mph);
        spec.two_sided = bool_of(args.find("two_sided"), spec.two_sided);
        spec.trains = trains_of_word(string_of(args.find("trains")), spec.trains);
        spec.abreast = std::clamp(number_of(args.find("abreast"), spec.abreast), 0.0, 50.0);
        return spec;
    };

    endpoint.add_tool({
        .name = "track_speed_post_models",
        .title = "The speed post models",
        .description = "The track scene's speed post models (docs/editor.md stage 5, part 3) track_place_speed_post and the kilometre post "
                       "generators copy plates and digits from: each model, how many posts use it and of what kinds (limit, end, "
                       "warning, post).",
        .input_schema = object_schema({}),
        .call =
            [this, result](const json5::Value&, const mcp::Reply& reply) {
                std::vector<json5::Value> list;
                for (const auto& t : speed_post_templates())
                    list.push_back(mcp::object_value({{"model", mcp::string_value(t.model)},
                                                      {"count", mcp::number_value(static_cast<double>(t.count))},
                                                      {"limit", mcp::number_value(static_cast<double>(t.kinds[0]))},
                                                      {"end", mcp::number_value(static_cast<double>(t.kinds[1]))},
                                                      {"warning", mcp::number_value(static_cast<double>(t.kinds[2]))},
                                                      {"post", mcp::number_value(static_cast<double>(t.kinds[3]))}}));
                reply(result(mcp::object_value({{"models", mcp::array_value(std::move(list))}})));
            },
    });

    endpoint.add_tool({
        .name = "track_place_speed_post",
        .title = "Place a speed post on the track",
        .description = "A speed post placed on the track nearest a place (one step of the undo; docs/editor.md stage 5, part 3): `model` "
                       "one of track_speed_post_models' (its plates and digits copied); `kind` limit, end, warning or post (a kilometre "
                       "post); `speed` (km/h, mph with `mph`), `number` (a kilometre post's), `trains` passenger, freight or both; an "
                       "item on its track and on each track within `abreast` metres. It stands on that place's side of the track, for "
                       "the trains that see it on their `stand` side (right default), `sideways` metres from the centre line (3 "
                       "default); `reversed` sets the way its trains run instead. Answers the object.",
        .input_schema = object_schema({{"model", typed_schema("string", "The model (track_speed_post_models).")},
                                       {"place", place_schema},
                                       {"kind", mcp::enum_schema({"limit", "end", "warning", "post"}, "What it says.")},
                                       {"speed", typed_schema("number", "The speed (km/h; mph with mph).")},
                                       {"number", typed_schema("number", "A kilometre post's number.")},
                                       {"two_sided", typed_schema("boolean", "A kilometre post: its trains see its number, the others the next kilometre (default true).")},
                                       {"mph", typed_schema("boolean", "A limit's or warning's speed in mph.")},
                                       {"trains", mcp::enum_schema({"passenger", "freight", "both"}, "The trains it is for.")},
                                       {"abreast", typed_schema("number", "Items also on the tracks within these metres (0 default).")},
                                       {"stand", mcp::enum_schema({"right", "left"}, "The side of its trains it stands on.")},
                                       {"sideways", typed_schema("number", "Metres from the track's centre line.")},
                                       {"reversed", typed_schema("boolean", "For the trains running against the path (instead of by the side).")},
                                       {"reach", typed_schema("number", "The track found within these metres (25 default).")},
                                       {"track", typed_schema("integer", "A track object's id: put on that one alone (between tracks side by side).")},
                                       {"name", typed_schema("string", "Its name.")}},
                                      {"model", "place"}),
        .changes = true,
        .call =
            [this, off, place_from, describe, result, spec_from](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto at = place_from(args.find("place"));
                if (!at) return reply(mcp::text_result("place: {tile_x, tile_z, x, z} needed", true));
                const auto saved_stand = stand;
                const auto saved_sideways = sideways;
                if (const auto* v = args.find("stand"); v && v->is_string()) stand = v->string == "left" ? track::TrackSide::left : track::TrackSide::right;
                sideways = std::clamp(number_of(args.find("sideways"), 3.0), 0.0, 50.0);
                auto placing_now = placing_at(*at, std::clamp(number_of(args.find("reach"), 25.0), 0.1, 500.0), only_track(args));
                stand = saved_stand;
                sideways = saved_sideways;
                if (!placing_now) return reply(mcp::text_result("no track there", true));
                if (const auto* v = args.find("reversed"); v && v->is_boolean()) placing_now->reversed = v->boolean;
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                const auto key = place_speed_post(string_of(args.find("model")), *placing_now, spec_from(args, SpeedPostSpec{}), string_of(args.find("name")), error);
                frame_.world->set_step_prefix({});
                if (!key) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });

    endpoint.add_tool({
        .name = "track_speed_post",
        .title = "Change a speed post",
        .description = "A speed post on the track changed (one step of the undo; docs/editor.md stage 5, part 3): `kind`, `speed`, `number`, "
                       "`mph`, `trains` as track_place_speed_post's; `abreast` (metres) makes its items again on its track and those "
                       "that near (the numbers kept on the tracks it stays on). Its items' own values go: the post's are theirs. "
                       "Its sign (a new model's own, a step of its own; the posts placed after it and the generators copy it from "
                       "this post): `digit_texture` (a texture of the route's TEXTURES or GLOBAL/TEXTURES: the digits 0-9 in a "
                       "4 x 4 grid, row by row), `plates` ([{x, y, z, turn}]: each plate's middle in the model, metres, and its turn "
                       "about y in degrees: 0 faces the model's -z, 180 its +z), `text_size` ([height, advance, "
                       "raise], metres). Answers the object.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"kind", mcp::enum_schema({"limit", "end", "warning", "post"}, "What it says.")},
                                       {"speed", typed_schema("number", "The speed.")},
                                       {"number", typed_schema("number", "A kilometre post's number.")},
                                       {"two_sided", typed_schema("boolean", "A kilometre post: its trains see its number, the others the next kilometre (default true).")},
                                       {"mph", typed_schema("boolean", "In mph.")},
                                       {"trains", mcp::enum_schema({"passenger", "freight", "both"}, "The trains it is for.")},
                                       {"abreast", typed_schema("number", "Its items made again on the tracks within these metres.")},
                                       {"digit_texture", typed_schema("string", "The digits' texture (4 x 4 grid of 0-9).")},
                                       {"plates", typed_schema("array", "[{x, y, z, turn}]: the plates' middles in the model, m; turn degrees about y.")},
                                       {"text_size", typed_schema("array", "[height, advance, raise], m.")}},
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, object_key, describe, result, spec_from](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = object_key(args);
                const auto spec = key ? speed_post_spec(*key) : std::nullopt;
                if (!spec) return reply(mcp::text_result("no speed post of that id in the track scene", true));
                // The sign's own fields, read before anything changes.
                std::optional<std::string> digits;
                std::optional<std::vector<track::SpeedPostPlate>> plates;
                std::optional<std::array<float, 3>> size;
                if (const auto* v = args.find("digit_texture")) {
                    if (!v->is_string()) return reply(mcp::text_result("digit_texture: a texture's file name", true));
                    digits = v->string;
                }
                if (const auto* v = args.find("plates")) {
                    if (!v->is_array() || v->items.size() > 8) return reply(mcp::text_result("plates: up to 8 of {x, y, z, turn}", true));
                    plates.emplace();
                    for (const auto& item : v->items) {
                        if (!item.is_object()) return reply(mcp::text_result("plates: each {x, y, z, turn}", true));
                        plates->push_back({static_cast<float>(number_of(item.find("x"), 0.0)), static_cast<float>(number_of(item.find("y"), 0.0)),
                                           static_cast<float>(number_of(item.find("z"), 0.0)),
                                           static_cast<float>(number_of(item.find("turn"), 0.0) * 3.14159265358979323846 / 180.0)});
                    }
                }
                if (const auto* v = args.find("text_size")) {
                    if (!v->is_array() || v->items.size() != 3 || !v->items[0].is_number() || !v->items[1].is_number() || !v->items[2].is_number())
                        return reply(mcp::text_result("text_size: [height, advance, raise]", true));
                    size = std::array<float, 3>{static_cast<float>(v->items[0].number), static_cast<float>(v->items[1].number),
                                                static_cast<float>(v->items[2].number)};
                }
                const auto* abreast = args.find("abreast");
                bool spec_given = abreast && abreast->is_number();
                for (const char* name : {"kind", "speed", "number", "two_sided", "mph", "trains"}) spec_given = spec_given || args.find(name);
                const bool sign_given = digits || plates || size;
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                if (spec_given || !sign_given)
                    error = set_speed_post(*key, spec_from(args, *spec), abreast && abreast->is_number(), tr("Change a speed post"));
                if (error.empty() && sign_given) error = set_speed_post_sign(*key, digits, plates, size, tr("Change a speed post's sign"));
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });

    endpoint.add_tool({
        .name = "track_chainage",
        .title = "Kilometre posts along the track",
        .description = "A kilometre post generator (docs/editor.md stage 5, part 3), one step of the undo: with `place` a new one on the "
                       "track nearest it (the kilometres growing the way the trains that see it on their `stand` side run, or along "
                       "the path; `reversed`: against it), else `id`'s changed. Its settings: `start` (km at its place), `length` "
                       "(m covered), `post_every`, `picket_every` (m; 0: no pickets), `post_model` (a speed post model's: its plates "
                       "and digits copied), `picket_model`, `sideways`, `abreast` (m: the tracks that near get the posts' items), `number` (at_post: a post's number the "
                       "chainage at it, the default; next_km: the kilometre beginning there). Its "
                       "posts and pickets are made again; `remove`: deleted instead. Answers the generator with its counts.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"place", place_schema},
                                       {"stand", mcp::enum_schema({"right", "left"}, "Its side of the way the kilometres grow.")},
                                       {"reversed", typed_schema("boolean", "The kilometres grow against the path (with place).")},
                                       {"start", typed_schema("number", "Kilometres at its place.")},
                                       {"length", typed_schema("number", "Metres of the track covered.")},
                                       {"post_every", typed_schema("number", "Metres between kilometre posts (1000 default).")},
                                       {"picket_every", typed_schema("number", "Metres between pickets (100 default; 0 none).")},
                                       {"post_model", typed_schema("string", "The posts' model (track_speed_post_models).")},
                                       {"picket_model", typed_schema("string", "The pickets' model (empty: none).")},
                                       {"sideways", typed_schema("number", "Metres from the track's centre line (3 default).")},
                                       {"track", typed_schema("integer", "A track object's id: put on that one alone.")},
                                       {"abreast", typed_schema("number", "Metres: the tracks this near get the posts' items (6 default).")},
                                       {"number", mcp::enum_schema({"at_post", "next_km"}, "A post's number: the chainage at it (default) or the kilometre beginning there.")},
                                       {"remove", typed_schema("boolean", "What it made deleted (not made again).")}}),
        .changes = true,
        .call =
            [this, off, place_from, object_key, describe, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto edit = [&](track::TrackChainage& c) {
                    c.start = number_of(args.find("start"), c.start);
                    c.length = std::clamp(number_of(args.find("length"), c.length), 0.0, 2000000.0);
                    c.post_every = std::clamp(number_of(args.find("post_every"), c.post_every), 10.0, 100000.0);
                    c.picket_every = std::clamp(number_of(args.find("picket_every"), c.picket_every), 0.0, 100000.0);
                    if (const auto* v = args.find("picket_model"); v && v->is_string() && lower(v->string) != lower(c.picket_model)) {
                        // Another model: its plates (a speed post model's), else none.
                        c.picket_model = v->string;
                        const auto* sample = template_post(c.picket_model);
                        c.picket_digit_texture = sample ? sample->digit_texture : std::string();
                        c.picket_plates = sample ? sample->plates : std::vector<track::SpeedPostPlate>{};
                        c.picket_text_size = sample ? sample->text_size : std::array<float, 3>{};
                    }
                    c.sideways = std::clamp(number_of(args.find("sideways"), c.sideways), 0.0, 50.0);
                    c.abreast = std::clamp(number_of(args.find("abreast"), c.abreast), 0.0, 50.0);
                    // Given again as it is: the model's sign copied anew (set since).
                    if (const auto* v = args.find("post_model"); v && v->is_string()) {
                        c.post_model = v->string;
                        for (const auto& t : speed_post_templates())
                            if (lower(t.model) == lower(c.post_model))
                                if (const auto* o = track_scene()->find(t.sample))
                                    if (const auto* sample = o->get<track::TrackSpeedPost>()) {
                                        c.digit_texture = sample->digit_texture;
                                        c.plates = sample->plates;
                                        c.text_size = sample->text_size;
                                    }
                    }
                    if (const auto* v = args.find("stand"); v && v->is_string()) c.side = v->string == "left" ? track::TrackSide::left : track::TrackSide::right;
                    if (const auto* v = args.find("number"); v && v->is_string())
                        c.number = v->string == "next_km" ? track::ChainageNumber::next_km : track::ChainageNumber::at_post;
                };
                frame_.world->set_step_prefix("MCP: ");
                std::optional<ObjectKey> key;
                std::string error;
                if (const auto at = place_from(args.find("place"))) {
                    const auto saved = std::tuple{stand, post_model, picket_model, chainage_start, chainage_length, chainage_posts, chainage_pickets,
                                                  chainage_abreast, sideways, chainage_next_km};
                    if (const auto* v = args.find("number"); v && v->is_string()) chainage_next_km = v->string == "next_km";
                    if (const auto* v = args.find("stand"); v && v->is_string()) stand = v->string == "left" ? track::TrackSide::left : track::TrackSide::right;
                    post_model = string_of(args.find("post_model"), post_model);
                    picket_model = string_of(args.find("picket_model"), picket_model);
                    chainage_start = number_of(args.find("start"), chainage_start);
                    chainage_length = std::clamp(number_of(args.find("length"), chainage_length), 0.0, 2000000.0);
                    chainage_posts = std::clamp(number_of(args.find("post_every"), chainage_posts), 10.0, 100000.0);
                    chainage_pickets = std::clamp(number_of(args.find("picket_every"), chainage_pickets), 0.0, 100000.0);
                    chainage_abreast = std::clamp(number_of(args.find("abreast"), chainage_abreast), 0.0, 50.0);
                    sideways = std::clamp(number_of(args.find("sideways"), 3.0), 0.0, 50.0);
                    auto placing_now = placing_at(*at, 25.0, only_track(args));
                    if (placing_now)
                        if (const auto* v = args.find("reversed"); v && v->is_boolean()) placing_now->reversed = v->boolean;
                    if (placing_now) key = place_chainage(*placing_now, {}, error);
                    else error = "no track there";
                    std::tie(stand, post_model, picket_model, chainage_start, chainage_length, chainage_posts, chainage_pickets, chainage_abreast, sideways,
                             chainage_next_km) = saved;
                } else {
                    key = object_key(args);
                    if (!key || !frame_.world->find(*key)->get<track::TrackChainage>()) error = "no kilometre post generator of that id (or give a place for a new one)";
                    else if (bool_of(args.find("remove"), false)) error = remake_chainage(*key, true, tr("Delete the kilometre posts")).error;
                    else error = edit_chainage(*key, edit, tr("Change the kilometre posts"));
                }
                frame_.world->set_step_prefix({});
                if (!key) return reply(mcp::text_result(error, true));
                auto value = describe(*key);
                if (!error.empty()) mcp::set_member(value, "error", mcp::string_value(error));
                reply(result(std::move(value)));
            },
    });
}

} // namespace openrts::editor
