// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The script mods' panel (ImGui): the game's "Scripts (mods)" window and
// the server window's «Моды» tab draw it (include/openrts/mods/panel.hpp).
// A control's meaning is in its label or the text beside it, never only in
// a tooltip; text wraps at the column's edge (ui/layout).

#include <openrts/mods/panel.hpp>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <imgui.h>

#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

namespace {

const char* state_text(const ModState state) {
    switch (state) {
    case ModState::running: return tr("works");
    case ModState::paused: return tr("is paused");
    default: return tr("did not load");
    }
}

// What a setting takes, in words: shown under its label and when a typed value does not fit.
std::string takes(const Setting& s) {
    if (s.initial.is_boolean()) return tr("yes or no");
    if (s.initial.is_string()) return tr("a text");
    if (s.min && s.max) return trf("a number from %g to %g", *s.min, *s.max);
    if (s.min) return trf("a number, %g or more", *s.min);
    if (s.max) return trf("a number, %g or less", *s.max);
    return tr("a number");
}

// The text a field shows for a value: a text as it is, a number as written.
std::string field_text(const core::json5::Value& value) {
    if (value.is_string()) return value.string;
    if (value.is_number()) return core::json5::number(value.number);
    return value_text(value);
}

void draw_setting(const ModStatus& mod, const Setting& s, const PanelActions& actions, PanelState& state) {
    const std::string key = mod.id + "/" + s.name;
    ImGui::PushID(s.name.c_str());
    const bool changed = !same_value(s.value, s.initial);
    if (s.initial.is_boolean()) {
        bool value = s.value.boolean;
        if (ui::wrapped_checkbox(s.label.c_str(), &value) && actions.set_setting) {
            core::json5::Value next = s.value;
            next.boolean = value;
            (void)actions.set_setting(mod.id, s.name, next);
        }
    } else {
        ui::wrapped_text((s.label + " (" + takes(s) + ")").c_str());
        const auto typing = state.typing.find(key);
        const std::string shown = typing != state.typing.end() ? typing->second : field_text(s.value);
        char buffer[512];
        std::snprintf(buffer, sizeof buffer, "%s", shown.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##value", buffer, sizeof buffer);
        if (ImGui::IsItemActive()) state.typing[key] = buffer;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            state.typing.erase(key);
            const auto value = s.parse(buffer);
            if (!value || !actions.set_setting || !actions.set_setting(mod.id, s.name, *value))
                state.refused[key] = trf("\"%s\" does not fit: %s expected", buffer, takes(s).c_str());
            else
                state.refused.erase(key);
        } else if (!ImGui::IsItemActive()) {
            state.typing.erase(key);
        }
    }
    if (const auto refused = state.refused.find(key); refused != state.refused.end()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0f, 0.55f, 0.50f, 1.0f});
        ui::wrapped_text(refused->second.c_str());
        ImGui::PopStyleColor();
    }
    if (changed) {
        ui::wrapped_hint(trf("mod.json5's default: %s", value_text(s.initial).c_str()).c_str());
        ui::same_line_for(tr("Back to the default"));
        if (ImGui::SmallButton(tr("Back to the default")) && actions.set_setting) {
            (void)actions.set_setting(mod.id, s.name, s.initial);
            state.refused.erase(key);
        }
    }
    ImGui::PopID();
}

} // namespace

// The debugger (stage 6): its breakpoints, each pass's stack and locals,
// and a line to set one. The game never stops at one.
void draw_breakpoints(const ModStatus& s, const PanelActions& actions, PanelState& state) {
    ImGui::TextUnformatted(tr("Breakpoints (the game does not stop; each pass keeps the stack and the locals):"));
    for (const auto& b : s.breakpoints) {
        ImGui::PushID((b.file + ":" + std::to_string(b.line)).c_str());
        ui::wrapped_text(trf("%s, line %d: passed %llu times", b.file.c_str(), b.line, static_cast<unsigned long long>(b.hits)).c_str());
        if (actions.clear_breakpoint && ImGui::Button(tr("Remove the breakpoint"))) actions.clear_breakpoint(s.id, b.file, b.line);
        for (const auto& frame : b.stack) ui::wrapped_hint(frame.c_str());
        for (const auto& [name, value] : b.locals) ui::wrapped_text((name + " = " + value).c_str());
        ImGui::PopID();
    }
    auto& file = state.typing[s.id + "/breakpoint_file"];
    auto& line = state.typing[s.id + "/breakpoint_line"];
    if (file.empty()) file = "client/main.luau";
    char file_buffer[256]{};
    file.copy(file_buffer, sizeof file_buffer - 1);
    ImGui::SetNextItemWidth((std::min)(240.0f, ui::visible_width() * 0.5f));
    if (ImGui::InputText(tr("Its file (a path in the mod)"), file_buffer, sizeof file_buffer)) file = file_buffer;
    char line_buffer[16]{};
    line.copy(line_buffer, sizeof line_buffer - 1);
    ImGui::SetNextItemWidth((std::min)(80.0f, ui::visible_width() * 0.5f));
    if (ImGui::InputText(tr("Line"), line_buffer, sizeof line_buffer, ImGuiInputTextFlags_CharsDecimal)) line = line_buffer;
    if (ImGui::Button(tr("Set a breakpoint at that line"))) {
        const auto why = actions.set_breakpoint(s.id, file, std::atoi(line.c_str()));
        if (why.empty()) state.refused.erase(s.id + "/breakpoint");
        else state.refused[s.id + "/breakpoint"] = why;
    }
    if (const auto it = state.refused.find(s.id + "/breakpoint"); it != state.refused.end()) ui::wrapped_hint(it->second.c_str());
}

void draw_mods_panel(const std::vector<ModStatus>& mods, const PanelOptions& options, const PanelActions& actions, PanelState& state) {
    if (mods.empty()) {
        ui::wrapped_hint(tr("no script mods"));
        return;
    }
    // Where a settings' window opens first: right of the panel's window
    // when there is room, else over the middle of the screen.
    constexpr float settings_width = 420.0f;
    const ImVec2 panel_at = ImGui::GetWindowPos();
    const float right = panel_at.x + ImGui::GetWindowWidth() + 8.0f;
    const auto* screen = ImGui::GetMainViewport();
    const ImVec2 settings_at = right + settings_width <= screen->WorkPos.x + screen->WorkSize.x
                                   ? ImVec2{right, panel_at.y}
                                   : ImVec2{screen->WorkPos.x + (screen->WorkSize.x - settings_width) * 0.5f, screen->WorkPos.y + screen->WorkSize.y * 0.2f};
    for (const auto& s : mods) {
        ImGui::PushID(s.id.c_str());
        const auto header = trf("%s %s (%s): %s", s.name.c_str(), s.version.c_str(), s.id.c_str(), state_text(s.state));
        const bool open = ImGui::CollapsingHeader((header + "###mod").c_str());
        // Why it stands, in its row (not only in a tooltip).
        if (s.state != ModState::running && !s.why.empty()) ui::wrapped_hint(s.why.c_str());
        // Its load (the processor's time) and what the game decides by (its operations).
        const auto ops = static_cast<unsigned long long>(s.last_ops);
        const double kb = static_cast<double>(s.memory) / 1024.0;
        ui::wrapped_text(
            (options.frames
                 ? trf("%.2f ms of the processor a frame on average, %.2f ms the last (%llu operations); memory %.0f KB; timers %zu, handlers %zu; errors %zu",
                       s.average_ms, s.last_ms, ops, kb, s.timers, s.connections, s.error_count)
                 : trf("%.2f ms of the processor a tick on average, %.2f ms the last (%llu operations); memory %.0f KB; timers %zu, handlers %zu; errors %zu",
                       s.average_ms, s.last_ms, ops, kb, s.timers, s.connections, s.error_count))
                .c_str());
        if (!s.reload_note.empty()) ui::wrapped_hint(trf("The last reload: %s", s.reload_note.c_str()).c_str());
        // Stage 5: its components on cars, their Ticks skipped over a car's time.
        if (s.car_components > 0)
            ui::wrapped_text(trf("On cars: %zu components; %llu car ticks skipped (over their time a car)", s.car_components,
                                 static_cast<unsigned long long>(s.car_ticks_skipped))
                                 .c_str());
        // Its buttons, each saying what it does.
        bool first = true;
        const auto button = [&first](const char* label) {
            if (!first) ui::same_line_for(label);
            first = false;
            return ImGui::Button(label);
        };
        if (s.state == ModState::running && actions.pause && button(tr("Pause the mod"))) actions.pause(s.id);
        if (s.state == ModState::paused && actions.resume && button(tr("Resume the mod"))) actions.resume(s.id);
        if (actions.reload && button(tr("Reload the mod"))) actions.reload(s.id);
        // Its settings' window, the button saying whether it is open.
        if (options.settings && !s.settings.empty()) {
            if (state.open_all_settings) state.settings_open.insert(s.id);
            const bool shown = state.settings_open.contains(s.id);
            const auto label = (shown ? trf("Its settings (%zu): close", s.settings.size()) : trf("Its settings (%zu)", s.settings.size())) + "###settings";
            if (button(label.c_str())) {
                if (shown) state.settings_open.erase(s.id);
                else state.settings_open.insert(s.id);
            }
        }
        if (open) {
            std::string permissions;
            for (const auto p : s.permissions) permissions += (permissions.empty() ? "" : ", ") + std::string(permission_label(p));
            ui::wrapped_text(trf("from %s; permissions: %s", s.from.c_str(), permissions.empty() ? tr("none") : permissions.c_str()).c_str());
            if (options.settings && s.settings.empty()) ui::wrapped_hint(tr("No settings in its mod.json5."));
            if (!s.errors.empty()) {
                ImGui::TextUnformatted(tr("Errors (each once, with how many times):"));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0f, 0.55f, 0.50f, 1.0f});
                for (const auto& e : s.errors) ui::wrapped_text((trf("×%zu ", e.count) + e.text).c_str());
                ImGui::PopStyleColor();
            }
            if (!s.debug.empty()) {
                ImGui::TextUnformatted(tr("Values (util.Debug):"));
                for (const auto& [name, value] : s.debug) ui::wrapped_text((name + " = " + value).c_str());
            }
            if (!s.lines.empty()) {
                ImGui::TextUnformatted(tr("Its last lines:"));
                for (const auto& line : s.lines) ui::wrapped_hint(line.c_str());
            }
            if (actions.set_breakpoint) draw_breakpoints(s, actions, state);
        }
        ImGui::PopID();
    }
    if (options.settings) state.open_all_settings = false;
    // The settings' windows (each its mod's; closed by its button or its ×).
    for (const auto& s : mods) {
        if (!options.settings || s.settings.empty() || !state.settings_open.contains(s.id)) continue;
        bool keep = true;
        ImGui::SetNextWindowPos(settings_at, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({settings_width, 0.0f}, ImGuiCond_FirstUseEver);
        const auto title = trf("The mod's settings: %s", s.name.c_str()) + "###mod_settings_" + s.id;
        if (ImGui::Begin(title.c_str(), &keep)) {
            ImGui::PushID(s.id.c_str());
            if (options.settings_by) ui::wrapped_hint(options.settings_by);
            for (const auto& setting : s.settings) draw_setting(s, setting, actions, state);
            ImGui::PopID();
        }
        ImGui::End();
        if (!keep) state.settings_open.erase(s.id);
    }
}

void draw_native_panel(const std::vector<ModHost::NativeModule>& modules, const bool enabled, const NativePanelActions& actions, PanelState& state) {
    using State = ModHost::NativeState;
    ImGui::PushID("native");
    ImGui::SeparatorText(tr("Mods' native modules (DLL)"));
    bool on = enabled;
    if (actions.enable && ui::wrapped_checkbox(tr("Mods' native modules: let the mods installed here load their own programs (DLL)"), &on))
        actions.enable(on);
    ui::wrapped_hint(tr("A native module is a program with full access to this computer: the files, the network, everything you can do "
                        "yourself. openRTS does not check what it does and cannot stop it; one that hangs or crashes takes the game with it. "
                        "Confirm only a file you trust. A server never sends them: each one is installed by hand."));
    if (modules.empty()) ui::wrapped_hint(tr("No mod here names a native module."));
    for (const auto& m : modules) {
        ImGui::PushID((m.mod + "/" + m.name).c_str());
        const char* what = m.state == State::loaded        ? tr("loaded, runs")
                           : m.state == State::allowed     ? tr("confirmed, not loaded now")
                           : m.state == State::unconfirmed ? tr("not confirmed")
                           : m.state == State::off         ? tr("native modules are off")
                           : m.state == State::missing     ? tr("its file is not there")
                                                           : tr("refused");
        ui::wrapped_text(trf("Mod %s, native module %s: %s", m.mod.c_str(), m.name.c_str(), what).c_str());
        if (!m.file.empty()) ui::wrapped_hint(trf("Its file: %s", m.file.c_str()).c_str());
        if (!m.hash.empty()) ui::wrapped_hint(trf("SHA-256 of the file: %s", m.hash.c_str()).c_str());
        if (m.state != State::loaded && m.state != State::allowed && !m.why.empty()) ui::wrapped_hint(m.why.c_str());
        if (m.state == State::unconfirmed && actions.confirm) {
            if (state.native_asking != m.hash) {
                if (ImGui::Button(tr("Confirm this file..."))) state.native_asking = m.hash;
            } else {
                ui::wrapped_text(trf("Load the program %s of the mod %s? It gets full access to this computer.", m.name.c_str(), m.mod.c_str()).c_str());
                if (ImGui::Button(tr("Yes, load this program"))) {
                    actions.confirm(m);
                    state.native_asking.clear();
                }
                ui::same_line_for(tr("Do not load it"));
                if (ImGui::Button(tr("Do not load it"))) state.native_asking.clear();
            }
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

} // namespace openrts::mods
