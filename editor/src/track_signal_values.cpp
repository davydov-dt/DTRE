// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The Track objects tool's signals: what RTS keeps of each (docs/editor.md,
// 2026-12-28): its letter, UnitFlags and DefaultAspect (the route
// database's SignalUnit), its sigcfg.dat shape and its heads' types, the
// raw fields; for the chosen one or for several at once, their letters
// beside the marks; the MCP tool on them. The build writes them
// (project/signal_units.hpp, track/build.hpp).

#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/core/core.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/project/signal_units.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace openrts::editor {

namespace look = ui::look;
using ui::tr;
using ui::trf;
using namespace objects_common;

namespace {

constexpr const char* several = "—"; // the chosen signals differ
constexpr double letters_within = 350.0; // m: letters drawn beside the marks this near the camera

// UnitFlags' ticks.
struct UnitFlag {
    std::uint32_t bit;
    const char* key;
    const char* text;
};
constexpr UnitFlag unit_flags[] = {
    {track::signal_unit_flags::entry, "entry", "Entry signal"},
    {track::signal_unit_flags::open, "open", "Open from the start"},
    {track::signal_unit_flags::block, "block", "Automatic block"},
};

[[nodiscard]] bool has_heads(const track::TrackSignal& signal, const bool back) {
    return std::any_of(signal.heads.begin(), signal.heads.end(), [&](const track::SignalHead& h) { return h.backward == back; });
}

[[nodiscard]] std::string title_of(std::string file) {
    file = file_name(file);
    if (const auto dot = file.rfind('.'); dot != std::string::npos) file.resize(dot);
    return file;
}

// A number as RTS writes its flags: given when left or Enter is pressed.
bool hex_field(const char* id, std::uint32_t& value) {
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "%08x", value);
    const bool entered = ImGui::InputText(id, buffer, sizeof buffer, ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue);
    if (!entered && !ImGui::IsItemDeactivatedAfterEdit()) return false;
    const auto given = static_cast<std::uint32_t>(std::strtoul(buffer, nullptr, 16));
    if (given == value) return false;
    value = given;
    return true;
}

// A list with a search in it: `row(wanted)` draws what holds the text (as
// core::fold_case makes it) and says how many it drew.
template <typename Rows>
void searched_list(const char* id, const char* now, char* text, const std::size_t size, const Rows& row) {
    if (!ImGui::BeginCombo(id, now, ImGuiComboFlags_HeightLargest)) return;
    if (ImGui::IsWindowAppearing()) {
        text[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(em * 20.0f);
    look::search_field("##search", tr("Search"), text, size);
    if (ImGui::BeginChild("##rows", {em * 20.0f, em * 14.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
        if (row(core::fold_case(text)) == 0) ui::wrapped_hint(tr("Nothing found."));
    ImGui::EndChild();
    ImGui::EndCombo();
}

} // namespace

std::string signal_letters(const track::TrackSignal& signal, const project::RouteSignalUnits* const original) {
    std::string out;
    for (const bool back : {false, true}) {
        if (!has_heads(signal, back)) continue;
        const auto name = project::signal_unit_values(signal, back, original).name.value_or(std::string());
        if (!name.empty()) out += (out.empty() ? "" : " / ") + name;
    }
    return out;
}

std::string next_signal_name(const std::string& last, const std::string& before) {
    const auto split = [](const std::string& name) -> std::optional<std::pair<std::string, long>> {
        auto at = name.size();
        while (at > 0 && name[at - 1] >= '0' && name[at - 1] <= '9') --at;
        if (at == name.size() || name.size() - at > 6) return std::nullopt;
        return std::pair{name.substr(0, at), std::strtol(name.c_str() + at, nullptr, 10)};
    };
    const auto a = split(last);
    if (!a) return {};
    // Shunting signals (М) and block signals (a number alone) go by odd and
    // even numbers, the others in a row; two named one after another say it.
    long step = a->first.empty() || a->first == "М" || a->first == "M" ? 2 : 1;
    if (const auto b = split(before); b && b->first == a->first && a->second != b->second && std::abs(a->second - b->second) <= 2)
        step = a->second - b->second;
    return a->second + step > 0 ? a->first + std::to_string(a->second + step) : std::string();
}

std::shared_ptr<const project::RouteSignalUnits> TrackObjectTools::original_units() { return track_.built().signal_units(frame_); }

std::vector<ObjectKey> TrackObjectTools::chosen_signals() const {
    std::vector<ObjectKey> out;
    if (!frame_.world) return out;
    const auto signal = [&](const ObjectKey& key) {
        const auto* object = key.scene.track ? frame_.world->find(key) : nullptr;
        return object && !object->parent() && object->get<track::TrackSignal>();
    };
    if (const auto active = frame_.world->active_choice(); !active || !signal(*active)) return out;
    for (const auto& key : frame_.world->choice())
        if (signal(key)) out.push_back(key);
    return out;
}

track::SignalUnit TrackObjectTools::signal_unit(const ObjectKey& key, const bool back) {
    const auto* object = frame_.world ? frame_.world->find(key) : nullptr;
    const auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
    return signal ? project::signal_unit_values(*signal, back, original_units().get()) : track::SignalUnit{};
}

std::string TrackObjectTools::edit_signals(const std::span<const ObjectKey> keys, const SignalEdit& edit, const std::string& name) {
    auto* world = frame_.world;
    if (!world) return "the live world is off";
    if (world->stepping()) return tr("A gesture is under way: finish it first.");
    std::string why = "not a signal on the track";
    bool any = false, changed = false;
    for (const auto& key : keys) {
        auto* object = world->find(key);
        auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
        if (!signal) continue;
        if (const auto fixed = world->why_fixed(key); !fixed.empty()) {
            why = fixed;
            continue;
        }
        any = true;
        bool begun = false;
        edit(*object, *signal, [&] {
            if (!begun) world->touch(key);
            begun = true;
        });
        if (begun) world->changed(key.scene);
        changed = changed || begun;
    }
    if (!any) return why;
    if (changed) world->commit(name);
    return {};
}

std::string TrackObjectTools::edit_signal_units(const std::span<const ObjectKey> keys, const bool back,
                                                const std::function<void(track::SignalUnit&)>& edit, const std::string& name) {
    const auto original = original_units();
    return edit_signals(
        keys,
        [&](scene::Object&, track::TrackSignal& signal, const std::function<void()>& begin) {
            const auto was = project::signal_unit_values(signal, back, original.get());
            auto now = was;
            edit(now);
            if (now == was) return;
            begin();
            auto& told = back ? signal.unit_back : signal.unit;
            if (now.name != was.name) told.name = now.name;
            if (now.flags != was.flags) told.flags = now.flags;
            if (now.default_aspect != was.default_aspect) told.default_aspect = now.default_aspect;
        },
        name);
}

std::string TrackObjectTools::set_signal_name(const ObjectKey& key, const bool back, const std::string& text) {
    const auto name = formats::signal_unit_name(text);
    const auto was = signal_unit(key, back).name.value_or(std::string());
    if (name == was) return {};
    auto error = edit_signal_units(std::span(&key, 1), back, [&](track::SignalUnit& unit) { unit.name = name; }, tr("Name a signal"));
    if (error.empty() && !name.empty()) named_before_ = std::exchange(named_last_, name);
    return error;
}

track::SignalHead TrackObjectTools::new_head(const formats::SignalSubObject& sub, const scene::Object& object) const {
    track::SignalHead head;
    head.sub_object = sub.index;
    const auto* type = config_ ? config_->find_type(sub.signal_type) : nullptr;
    head.type = type && !type->display_name.empty() ? type->display_name : sub.signal_type;
    // A part that faces back is for the trains the other way (so in every
    // installed route).
    head.backward = sub.back_facing;
    if (const auto* a = object.get<track::TrackAttachment>())
        if (const auto place = track::attached_place(object.scene(), *a, pieces())) head.angle = signal_angle(place->track.heading + (head.backward ? pi : 0.0));
    return head;
}

std::string TrackObjectTools::set_signal_shape(const std::span<const ObjectKey> keys, const std::string& shape_file, const std::string& name) {
    const auto config = signal_config();
    const auto* shape = config ? config->find_shape(file_name(shape_file)) : nullptr;
    if (!shape) return "no such signal shape in the route's sigcfg.dat: " + shape_file;
    return edit_signals(
        keys,
        [&](scene::Object& object, track::TrackSignal& signal, const std::function<void()>& begin) {
            auto* model = object.get<scene::Model>();
            const auto was_file = model ? file_name(model->file.path) : std::string();
            const auto* was = config->find_shape(was_file);
            if (was == shape) return;
            begin();
            if (!model) model = &object.add<scene::Model>();
            std::uint32_t shown = 0;
            std::vector<track::SignalHead> heads;
            for (const auto& sub : shape->sub_objects) {
                if (sub.index >= 32) continue;
                bool on = !sub.optional || sub.default_on;
                // The same optional part (a footing, a ladder) as it was.
                if (was && sub.optional)
                    for (const auto& old : was->sub_objects)
                        if (old.index == sub.index && old.optional && lower(old.name) == lower(sub.name)) on = (signal.sub_objects >> sub.index) & 1u;
                if (!on) continue;
                shown |= 1u << sub.index;
                if (sub.kind != formats::SignalSubObjectKind::signal_head) continue;
                auto head = new_head(sub, object);
                // The head that was there keeps its place, its item and its way.
                for (const auto& old : signal.heads)
                    if (old.sub_object == sub.index && old.backward == head.backward) {
                        const auto type = head.type;
                        head = old;
                        head.type = type;
                    }
                heads.push_back(std::move(head));
            }
            // Its name in the scene, where it was the shape's.
            if (lower(object.name) == lower(title_of(was_file))) object.name = title_of(shape->file);
            else if (!was_file.empty() && lower(object.name).starts_with(lower(was_file))) object.name = shape->file + object.name.substr(was_file.size());
            model->file.path = shape->file;
            signal.sub_objects = shown;
            signal.heads = std::move(heads);
        },
        name);
}

std::string TrackObjectTools::set_head_type(const std::span<const ObjectKey> keys, const std::uint32_t sub_object, const std::string& type, const std::string& name) {
    const auto config = signal_config();
    const auto* known = config ? config->find_type(type) : nullptr;
    if (!known) return "no such signal type in the route's sigcfg.dat: " + type;
    bool there = false;
    auto error = edit_signals(
        keys,
        [&](scene::Object&, track::TrackSignal& signal, const std::function<void()>& begin) {
            for (auto& head : signal.heads) {
                if (head.sub_object != sub_object) continue;
                there = true;
                if (config->find_type(head.type) == known) continue;
                begin();
                head.type = known->display_name.empty() ? known->name : known->display_name;
            }
        },
        name);
    if (error.empty() && !there) return "the signal has no head of that sub-object";
    return error;
}

// The letters beside the marks: the nearest first, none over another.
void TrackObjectTools::draw_letters(ImDrawList* list, const std::vector<std::tuple<double, ImVec2, const track::TrackSignal*, bool>>& marks) {
    const auto original = original_units();
    auto near = marks;
    std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) {
        return std::get<3>(a) != std::get<3>(b) ? std::get<3>(a) : std::get<0>(a) < std::get<0>(b);
    });
    std::vector<ImRect> taken;
    for (const auto& [distance, at, signal, chosen] : near) {
        if (distance > letters_within && !chosen) continue;
        const auto text = signal_letters(*signal, original.get());
        if (text.empty()) continue;
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const ImRect box({at.x + 8.0f, at.y - size.y * 0.5f - 1.0f}, {at.x + size.x + 16.0f, at.y + size.y * 0.5f + 1.0f});
        if (std::any_of(taken.begin(), taken.end(), [&](const ImRect& other) { return other.Overlaps(box); })) continue;
        taken.push_back(box);
        list->AddRectFilled(box.Min, box.Max, IM_COL32(0, 0, 0, 150), 3.0f);
        list->AddText({box.Min.x + 4.0f, box.Min.y + 1.0f}, chosen ? colour_chosen : IM_COL32(255, 255, 255, 235), text.c_str());
    }
}

// The window

void TrackObjectTools::take_name() {
    if (!name_edit_) return;
    const auto edit = *std::exchange(name_edit_, std::nullopt);
    const auto error = set_signal_name(edit.key, edit.back, edit.text);
    if (!error.empty()) last_result_ = error;
}

void TrackObjectTools::name_field(const ObjectKey& key, const bool back, const std::string& now) {
    const bool mine = name_edit_ && name_edit_->key == key && name_edit_->back == back;
    char buffer[96];
    std::snprintf(buffer, sizeof buffer, "%s", mine ? name_edit_->text.c_str() : now.c_str());
    // Nothing yet, and the last one named has a number: Enter takes the next.
    const auto next = now.empty() ? next_signal_name(named_last_, named_before_) : std::string();
    const auto hint = next.empty() ? std::string(tr("none")) : trf("%s: Enter", next.c_str());
    ImGui::PushID(static_cast<int>(key.id));
    ImGui::PushID(back);
    if (focus_name_) {
        ImGui::SetKeyboardFocusHere();
        focus_name_ = false;
    }
    const bool entered = ImGui::InputTextWithHint("##letter", hint.c_str(), buffer, sizeof buffer, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const bool active = ImGui::IsItemActive();
    ImGui::PopID();
    ImGui::PopID();
    name_drawn_ = name_drawn_ || mine || active;
    const std::string shown = mine ? name_edit_->text : now;
    // Typed: kept until the field is left (a click on the picture leaves it
    // for another signal at once).
    if (shown != buffer) name_edit_ = NameEdit{key, back, buffer};
    if (entered) {
        name_edit_ = NameEdit{key, back, *buffer ? std::string(buffer) : next};
        take_name();
    } else if (!active && name_edit_ && name_edit_->key == key && name_edit_->back == back) {
        take_name();
    }
}

void TrackObjectTools::signal_values_ui(const std::vector<ObjectKey>& keys, const bool back, const bool with_type) {
    std::vector<track::SignalUnit> units;
    units.reserve(keys.size());
    for (const auto& key : keys) units.push_back(signal_unit(key, back));
    if (units.empty()) return;
    const auto& now = units.back();
    const auto say = [&](const std::string& error) {
        if (!error.empty()) last_result_ = error;
    };
    look::begin_form(back ? "##signal_back" : "##signal", 0.36f);
    look::form_row(tr("Letter"));
    if (keys.size() == 1) {
        name_field(keys.front(), back, now.name.value_or(std::string()));
    } else {
        std::string names;
        for (std::size_t i = 0; i < units.size() && i < 12; ++i)
            names += (i ? ", " : "") + (units[i].name && !units[i].name->empty() ? *units[i].name : std::string(several));
        if (units.size() > 12) names += ", ...";
        ui::wrapped_text(names.c_str());
    }
    if (with_type) {
        look::form_row(tr("Type"));
        shape_field(keys);
    }
    look::form_row(tr("Default aspect"));
    const bool aspects_differ = std::any_of(units.begin(), units.end(), [&](const track::SignalUnit& u) { return u.default_aspect != now.default_aspect; });
    if (ImGui::BeginCombo("##aspect", aspects_differ ? several : now.default_aspect->c_str())) {
        for (int i = 0; i <= static_cast<int>(formats::SignalAspect::clear_2); ++i) {
            const std::string aspect = formats::to_string(static_cast<formats::SignalAspect>(i));
            if (ImGui::Selectable(aspect.c_str(), !aspects_differ && *now.default_aspect == aspect))
                say(edit_signal_units(keys, back, [&](track::SignalUnit& unit) { unit.default_aspect = aspect; }, tr("Set a signal's default aspect")));
        }
        ImGui::EndCombo();
    }
    look::end_form();
    // The flags: one that only some have is neither on nor off.
    std::uint32_t all = ~0u, any = 0;
    for (const auto& unit : units) {
        all &= unit.flags.value_or(0);
        any |= unit.flags.value_or(0);
    }
    ImGui::PushID(back ? "##flags_back" : "##flags");
    bool first = true;
    for (const auto& flag : unit_flags) {
        if (!first) look::same_line_for_box(tr(flag.text));
        first = false;
        bool on = (all & flag.bit) != 0;
        const bool some = !on && (any & flag.bit) != 0;
        if (some) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
        const bool given = look::checkbox(tr(flag.text), &on);
        if (some) ImGui::PopItemFlag();
        if (given)
            say(edit_signal_units(
                keys, back, [&](track::SignalUnit& unit) { unit.flags = on ? *unit.flags | flag.bit : *unit.flags & ~flag.bit; }, tr("Change a signal's flags")));
    }
    if (const auto other = any & ~track::signal_unit_flags::known; other != 0) ui::wrapped_hint(trf("Other flags, kept: %08x", other).c_str());
    ImGui::PopID();
}

void TrackObjectTools::shape_field(const std::vector<ObjectKey>& keys) {
    const auto shape_of = [&](const ObjectKey& key) {
        const auto* object = frame_.world->find(key);
        const auto* model = object ? object->get<scene::Model>() : nullptr;
        return model ? file_name(model->file.path) : std::string();
    };
    const auto now = shape_of(keys.back());
    const bool differ = std::any_of(keys.begin(), keys.end(), [&](const ObjectKey& key) { return lower(shape_of(key)) != lower(now); });
    const auto config = signal_config();
    searched_list("##shape", differ ? several : now.c_str(), list_search_, sizeof list_search_, [&](const std::string& wanted) {
        std::size_t drawn = 0;
        if (config)
            for (const auto& shape : config->shapes) {
                const std::string name = shape.file + (shape.description.empty() ? "" : " - " + shape.description);
                if (!wanted.empty() && core::fold_case(name).find(wanted) == std::string::npos) continue;
                ++drawn;
                if (!ImGui::Selectable(name.c_str(), !differ && config->find_shape(now) == &shape)) continue;
                if (const auto error = set_signal_shape(keys, shape.file, tr("Change a signal's type")); !error.empty()) last_result_ = error;
                ImGui::CloseCurrentPopup();
            }
        return drawn;
    });
}

// The heads: each one's type, for one signal its way too.
void TrackObjectTools::heads_ui(const std::vector<ObjectKey>& keys, const formats::SignalShape& shape) {
    auto* world = frame_.world;
    const auto key = keys.back();
    const auto* object = world->find(key);
    const auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
    const auto config = signal_config();
    if (!signal || !config || signal->heads.empty()) return;
    look::section(tr("Heads"));
    for (const auto& head : std::vector(signal->heads)) {
        ImGui::PushID(static_cast<int>(head.sub_object));
        const formats::SignalSubObject* part = nullptr;
        for (const auto& sub : shape.sub_objects)
            if (sub.index == head.sub_object) part = &sub;
        bool differ = false;
        for (const auto& other : keys)
            if (const auto* o = world->find(other); o && o->get<track::TrackSignal>())
                for (const auto& h : o->get<track::TrackSignal>()->heads) differ = differ || (h.sub_object == head.sub_object && lower(h.type) != lower(head.type));
        look::begin_form("##head", 0.36f);
        look::form_row(trf("%u %s", head.sub_object, part ? part->name.c_str() : "").c_str());
        searched_list("##type", differ ? several : head.type.c_str(), list_search_, sizeof list_search_, [&](const std::string& wanted) {
            std::size_t drawn = 0;
            for (const auto t : formats::fitting_signal_types(*config, part ? part->signal_type : head.type)) {
                const auto& type = config->types[t];
                auto name = type.display_name.empty() ? type.name : type.display_name;
                if (part && config->find_type(part->signal_type) == &type) name += std::string(" ") + tr("(the shape's own)");
                if (!wanted.empty() && core::fold_case(name).find(wanted) == std::string::npos) continue;
                ++drawn;
                if (!ImGui::Selectable(name.c_str(), !differ && config->find_type(head.type) == &type)) continue;
                if (const auto error = set_head_type(keys, head.sub_object, type.name, tr("Change a signal head's type")); !error.empty()) last_result_ = error;
                ImGui::CloseCurrentPopup();
            }
            return drawn;
        });
        look::end_form();
        if (keys.size() == 1) {
            std::string way = tr("its way: none (no link)");
            if (head.route.id != 0) {
                const auto* t = object->scene().find(head.route.id);
                way = trf("its way: %s, path %u (the build works its link out)", t ? World::label(*t).c_str() : tr("(its track is gone)"), head.route_path);
            } else if (!head.links.empty()) {
                way = trf("its way: RTS's link (junction %u, branch %u)", head.links.front().junction, head.links.front().values[1]);
            }
            ui::wrapped_hint(way.c_str());
            if (ui::wrapped_button(tr("Choose its way: click the switch's track"))) choosing_way_ = std::pair{key, head.sub_object};
            if (head.route.id != 0) {
                ui::same_line_for(tr("No way"));
                if (ImGui::Button(tr("No way"))) {
                    const auto error = set_head_way(key, head.sub_object, std::nullopt, tr("Clear a signal head's way"));
                    if (!error.empty()) last_result_ = error;
                }
            }
        }
        ImGui::PopID();
    }
}

// The fields as the files have them.
void TrackObjectTools::raw_ui(const ObjectKey& key) {
    if (!ImGui::CollapsingHeader(tr("Raw RTS values"))) return;
    const auto* object = frame_.world->find(key);
    const auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
    if (!signal) return;
    const std::span<const ObjectKey> one(&key, 1);
    const auto name = tr("Change a signal's raw values");
    const auto say = [&](const std::string& error) {
        if (!error.empty()) last_result_ = error;
    };
    look::begin_form("##raw", 0.42f);
    for (const bool back : {false, true}) {
        if (!has_heads(*signal, back)) continue;
        auto flags = signal_unit(key, back).flags.value_or(0);
        look::form_row(back ? tr("UnitFlags, the other way") : "UnitFlags");
        if (hex_field(back ? "##unit_flags_back" : "##unit_flags", flags))
            say(edit_signal_units(one, back, [&](track::SignalUnit& unit) { unit.flags = flags; }, name));
    }
    for (const bool collide : {false, true}) {
        auto value = collide ? signal->collide_flags : signal->static_flags;
        look::form_row(collide ? "CollideFlags" : "StaticFlags");
        if (hex_field(collide ? "##collide_flags" : "##static_flags", value))
            say(edit_signals(
                one,
                [&](scene::Object&, track::TrackSignal& s, const std::function<void()>& begin) {
                    begin();
                    (collide ? s.collide_flags : s.static_flags) = value;
                },
                name));
    }
    for (const auto& head : std::vector(signal->heads)) {
        ImGui::PushID(static_cast<int>(head.sub_object));
        const auto edit = [&](const std::function<void(track::SignalHead&)>& change) {
            say(edit_signals(
                one,
                [&](scene::Object&, track::TrackSignal& s, const std::function<void()>& begin) {
                    begin();
                    for (auto& h : s.heads)
                        if (h.sub_object == head.sub_object) change(h);
                },
                name));
        };
        ImGui::Spacing();
        look::form_row(trf("Head %u: item", head.sub_object).c_str());
        ui::wrapped_text(head.item ? std::to_string(*head.item).c_str() : tr("(the build gives one)"));
        look::form_row(trf("Head %u: flags", head.sub_object).c_str());
        if (auto flags = head.flags; hex_field("##head_flags", flags)) edit([&](track::SignalHead& h) { h.flags = flags; });
        look::form_row(trf("Head %u: angle, radians", head.sub_object).c_str());
        double angle = head.angle;
        ImGui::InputDouble("##head_angle", &angle, 0.0, 0.0, "%.5f");
        if (ImGui::IsItemDeactivatedAfterEdit() && static_cast<float>(angle) != head.angle) edit([&](track::SignalHead& h) { h.angle = static_cast<float>(angle); });
        for (const auto& link : head.links) {
            look::form_row(trf("Head %u: link", head.sub_object).c_str());
            ui::wrapped_text(trf("junction %u: %u %u %u", link.junction, link.values[0], link.values[1], link.values[2]).c_str());
        }
        ImGui::PopID();
    }
    look::end_form();
}

void TrackObjectTools::signals_ui(const std::vector<ObjectKey>& keys) {
    auto* world = frame_.world;
    const auto key = keys.back();
    auto* object = world->find(key);
    const auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
    if (!signal) return;
    const bool one = keys.size() == 1;
    look::section(one ? tr("The chosen signal") : trf("Signals chosen: %zu", keys.size()).c_str());
    const auto fixed = one ? world->why_fixed(key) : std::string();
    if (!fixed.empty()) look::note(look::Icon::lock, fixed.c_str());
    ImGui::BeginDisabled(!fixed.empty());
    // A mast with heads for both ways is two signals to RTS, each with its values.
    const auto every = [&](const bool back) {
        return std::all_of(keys.begin(), keys.end(), [&](const ObjectKey& k) {
            const auto* o = world->find(k);
            const auto* s = o ? o->get<track::TrackSignal>() : nullptr;
            return s && has_heads(*s, back);
        });
    };
    const bool behind = every(true), ahead = every(false) || !behind;
    if (ahead) signal_values_ui(keys, false, true);
    if (ahead && behind) look::section(tr("Its heads the other way"));
    if (behind) signal_values_ui(keys, true, !ahead);
    if (one && signal_ui) signal_ui(key);
    // Where it stands.
    if (one) {
        ImGui::Spacing();
        ui::wrapped_hint(placed_text(*object).c_str());
    }
    std::vector<ObjectKey> on_track;
    for (const auto& k : keys)
        if (const auto* o = world->find(k); o && o->get<track::TrackAttachment>()) on_track.push_back(k);
    if (!on_track.empty()) {
        if (ImGui::Button(tr("To the other side (Tab)"))) other_side(on_track);
        ui::same_line_for(tr("Turn round (F)"));
        if (ImGui::Button(tr("Turn round (F)"))) turn_round(on_track);
    }
    // Its parts, by its shape.
    const auto config = signal_config();
    const auto shape_of = [&](const ObjectKey& k) -> const formats::SignalShape* {
        const auto* o = world->find(k);
        const auto* model = o ? o->get<scene::Model>() : nullptr;
        return config && model ? config->find_shape(file_name(model->file.path)) : nullptr;
    };
    const auto* shape = shape_of(key);
    if (!shape) {
        ui::wrapped_hint(tr("Its shape is not in the route's sigcfg.dat: its sub-objects are not listed."));
    } else if (std::all_of(keys.begin(), keys.end(), [&](const ObjectKey& k) { return shape_of(k) == shape; })) {
        heads_ui(keys, *shape);
        if (one) sub_objects_ui(key, *shape);
    }
    if (one) raw_ui(key);
    ImGui::EndDisabled();
}

// MCP

void TrackObjectTools::add_signal_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "track_signal_values",
        .title = "A signal's RTS values",
        .description = "What RTS keeps of a signal (the route database's SignalUnit, docs/editor.md 2026-12-28), read and, with values "
                       "given, set, one step of the undo: `letter` its name (\"\": none), `entry`, `open`, `block` UnitFlags' known bits, `flags` "
                       "UnitFlags whole, `default_aspect` (STOP, STOP_AND_PROCEED, RESTRICTING, APPROACH_1..3, CLEAR_1, CLEAR_2); `back`: "
                       "of its heads for the trains the other way; `shape`: another sigcfg shape in its place (its letter, items and ways "
                       "kept). `ids`: several signals at once. Answers each one's values both ways.",
        .input_schema = object_schema({{"id", typed_schema("integer", "The signal's id in the track scene.")},
                                       {"ids", typed_schema("array", "Several signals' ids.")},
                                       {"back", typed_schema("boolean", "Its heads for the trains the other way.")},
                                       {"letter", typed_schema("string", "Its name.")},
                                       {"entry", typed_schema("boolean", "UnitFlags 1: an entry signal.")},
                                       {"open", typed_schema("boolean", "UnitFlags 2: open from the start.")},
                                       {"block", typed_schema("boolean", "UnitFlags 4: an automatic block signal.")},
                                       {"flags", typed_schema("integer", "UnitFlags whole.")},
                                       {"default_aspect", typed_schema("string", "DefaultAspect.")},
                                       {"shape", typed_schema("string", "A sigcfg shape's file (track_signal_shapes).")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                auto* world = frame_.world;
                if (!world || !world->active()) return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                if (world->stepping()) return reply(mcp::text_result("a gesture is under way in the editor: try again", true));
                std::vector<ObjectKey> keys;
                const auto take = [&](const json5::Value* id) {
                    if (id && id->is_number()) keys.push_back({SceneKey::track_scene(), static_cast<scene::ObjectId>(id->number)});
                };
                take(args.find("id"));
                if (const auto* ids = args.find("ids"); ids && ids->is_array())
                    for (const auto& id : ids->items) take(&id);
                for (const auto& key : keys)
                    if (const auto* object = world->find(key); !object || !object->get<track::TrackSignal>())
                        return reply(mcp::text_result("no signal of the id " + std::to_string(key.id), true));
                if (keys.empty()) return reply(mcp::text_result("id or ids: a signal of the track scene", true));
                const bool back = bool_of(args.find("back"), false);
                std::string aspect;
                if (const auto* v = args.find("default_aspect"); v && v->is_string()) {
                    const auto known = formats::signal_aspect_from_name(v->string);
                    if (!known || *known > formats::SignalAspect::clear_2) return reply(mcp::text_result("no such aspect: " + v->string, true));
                    aspect = formats::to_string(*known);
                }
                world->set_step_prefix("MCP: ");
                std::string error;
                if (const auto* v = args.find("shape"); v && v->is_string()) error = set_signal_shape(keys, v->string, tr("Change a signal's type"));
                if (error.empty())
                    error = edit_signal_units(
                        keys, back,
                        [&](track::SignalUnit& unit) {
                            if (const auto* v = args.find("letter"); v && v->is_string()) unit.name = formats::signal_unit_name(v->string);
                            if (const auto* v = args.find("flags"); v && v->is_number() && v->number >= 0.0) unit.flags = static_cast<std::uint32_t>(v->number);
                            for (const auto& flag : unit_flags)
                                if (const auto* v = args.find(flag.key); v && v->is_boolean()) unit.flags = v->boolean ? *unit.flags | flag.bit : *unit.flags & ~flag.bit;
                            if (!aspect.empty()) unit.default_aspect = aspect;
                        },
                        tr("Change a signal's values"));
                world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                std::vector<json5::Value> list;
                for (const auto& key : keys) {
                    const auto* object = world->find(key);
                    const auto* signal = object->get<track::TrackSignal>();
                    const auto* model = object->get<scene::Model>();
                    std::vector<std::pair<std::string, json5::Value>> members{{"id", mcp::number_value(static_cast<double>(key.id))},
                                                                              {"shape", mcp::string_value(model ? file_name(model->file.path) : std::string())}};
                    for (const bool way : {false, true}) {
                        if (way && !has_heads(*signal, true)) continue;
                        const auto unit = signal_unit(key, way);
                        members.emplace_back(way ? "back" : "values", mcp::object_value({{"letter", mcp::string_value(*unit.name)},
                                                                                       {"flags", mcp::number_value(*unit.flags)},
                                                                                       {"default_aspect", mcp::string_value(*unit.default_aspect)}}));
                    }
                    list.push_back(mcp::object_value(std::move(members)));
                }
                reply(mcp::text_result(json5::write(mcp::object_value({{"signals", mcp::array_value(std::move(list))}}), {.strict = true})));
            },
    });
}

} // namespace openrts::editor
