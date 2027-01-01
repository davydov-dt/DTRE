// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "players_panel.hpp"

#include <cmath>
#include <cstdio>
#include <string>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#endif

#include <openrts/formats/route_world.hpp>

#include "net_session.hpp"
#include "train_view.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

glm::vec3 scene_of(const formats::RoutePosition& at, const formats::RoutePosition& origin) {
    constexpr double tile = formats::route_tile_size;
    return {static_cast<float>((at.tile_x - origin.tile_x) * tile + at.x - origin.x), static_cast<float>(at.y - origin.y),
            static_cast<float>((at.tile_z - origin.tile_z) * tile + at.z - origin.z)};
}

std::string distance_text(const float metres) {
    char text[32];
    if (metres >= 1000.0f) {
        std::snprintf(text, sizeof text, tr("%.1f km"), metres / 1000.0f);
    } else {
        std::snprintf(text, sizeof text, tr("%.0f m"), metres);
    }
    return text;
}

} // namespace

void collect_player_labels(const NetSession& net, const TrainView* trains, std::vector<WorldLabel>& labels, const glm::vec3& eye,
                           const formats::RoutePosition& origin, const float range) {
    for (const auto& p : net.players(trains)) {
        const auto at = scene_of(p.at, origin);
        const float d = glm::length(at - eye);
        if (d > range || d < 1.5f) continue;
        // A little over his eye; through walls too: he is to be found.
        labels.push_back({.position = at + glm::vec3{0.0f, 0.45f, 0.0f},
                          .text = p.nick + "  " + distance_text(d),
                          .colour = 0xff80ffc0u,
                          .occludable = false,
                          .key = 0x504C0000u + p.user});
    }
}

bool draw_players_section(NetSession& net, const TrainView& trains, const glm::vec3& eye, const formats::RoutePosition& origin,
                          bool& names) {
    bool changed = false;
#ifdef OPENRTS_HAS_IMGUI
    (void)trains;
    ImGui::SeparatorText(tr("Players"));
    // The link: which protocol, how long a ping's way there and back.
    if (net.protocol() == 2) {
        const double ping = net.round_trip_ms();
        ImGui::TextWrapped("%s", ping < 0.0 ? tr("The link: openRTS's protocol 2; the ping not measured yet.")
                                            : trf("The link: openRTS's protocol 2; ping %.0f ms.", ping).c_str());
    } else {
        ImGui::TextWrapped("%s", tr("The link: RTS's protocol (an older server)."));
    }
    changed = ImGui::Checkbox(tr("Names of the players over the world"), &names);
    const auto& help = net.help();
    const bool helping = help && help->state == net::HelperState::helping;
    const bool waiting = help && help->state == net::HelperState::waiting;
    // A train's owners (docs/train-owners.md): ours with others.
    if (net.owners_server()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("A train here may have several owners: a coupling or the dispatcher makes a player one; each sits in "
                                     "his own cab."));
        ImGui::TextDisabled("%s", tr("Anyone may come aboard (Enter at a door) when its passenger doors stand open; the ticks by a player "
                                     "give him, on your trains, the doors (in through any door) and the controls (a cab's switches)."));
        ImGui::PopTextWrapPos();
    }
    if (help && help->guest()) {
        const auto label = net.train_label(help->train);
        ImGui::TextWrapped("%s", help->state == net::HelperState::guest_controls
                                     ? trf("A guest aboard train %s, with the controls.", label.c_str()).c_str()
                                     : trf("A guest aboard train %s: its controls are its owners'.", label.c_str()).c_str());
        if (ImGui::Button(tr("Leave the train"))) net.stop_helping();
    } else if (help && help->state == net::HelperState::refused && net.owners_server()) {
        ImGui::TextWrapped("%s", tr("Its doors are shut: in when its passenger doors stand open, or with an owner's \"doors\" right."));
    } else if (help && help->state == net::HelperState::owner) {
        const auto label = net.train_label(help->train);
        // The server runs it: he is its engineer (testers 2026-12-13).
        ImGui::TextWrapped("%s", help->engineer == 0 ? trf("You drive train %s; the server computes it.", label.c_str()).c_str()
                                                     : trf("Train %s is yours with others; %s's openRTS runs it.", label.c_str(), help->nick.c_str()).c_str());
        if (ImGui::Button(help->engineer == 0 ? tr("Give the train up") : tr("Give my share of the train up"))) net.stop_helping();
    } else if (help && help->state == net::HelperState::owner_away) {
        ImGui::TextWrapped("%s", trf("Train %s is yours with others; it stands: %s is not in the game.", net.train_label(help->train).c_str(),
                                     help->nick.c_str())
                                     .c_str());
        if (ImGui::Button(tr("Give my share of the train up"))) net.stop_helping();
    } else if (helping && help->engineer == 0) {
        ImGui::TextWrapped("%s", trf("You drive train %s; the server computes it.", net.train_label(help->train).c_str()).c_str());
        if (ImGui::Button(tr("Give the train up"))) net.stop_helping();
    } else if (helping) {
        ImGui::TextWrapped("%s", trf("You are %s's helper (train %s).", help->nick.c_str(), net.train_label(help->train).c_str()).c_str());
        if (ImGui::Button(tr("Stop helping"))) net.stop_helping();
    } else if (waiting) {
        ImGui::TextWrapped("%s", trf("Asked %s to take you as the helper: waiting for the answer.", help->nick.c_str()).c_str());
        if (ImGui::Button(tr("Cancel"))) net.stop_helping();
    } else if (help && help->state == net::HelperState::refused) {
        ImGui::TextWrapped("%s", trf("%s did not take you as the helper.", help->nick.c_str()).c_str());
    } else if (help && help->state == net::HelperState::cannot) {
        ImGui::TextWrapped("%s", tr("Cannot be the helper there: nobody drives that train with openRTS."));
    }
    const auto players = net.players();
    if (players.empty()) ImGui::TextDisabled("%s", tr("No other players heard yet."));
    for (const auto& p : players) {
        const float d = glm::length(scene_of(p.at, origin) - eye);
        // Our rights for him on our trains (stage 2): labelled ticks.
        if (net.owners_server()) {
            const auto rights = net.rights_for(p.nick);
            bool doors = (rights & net::rights_doors) != 0, controls = (rights & net::rights_controls) != 0;
            bool changed = ImGui::Checkbox((std::string(tr("doors")) + "##doors" + std::to_string(p.user)).c_str(), &doors);
            ImGui::SameLine();
            changed |= ImGui::Checkbox((std::string(tr("controls")) + "##controls" + std::to_string(p.user)).c_str(), &controls);
            ImGui::SameLine();
            if (changed)
                net.set_rights(p.nick, static_cast<std::uint8_t>((doors ? net::rights_doors : 0) | (controls ? net::rights_controls : 0)));
        }
        if (p.train != 0) {
            ImGui::TextUnformatted(
                trf("%s: in train %s, %s", p.nick.c_str(), net.train_label(p.train).c_str(), distance_text(d).c_str()).c_str());
            // In his train: ask to help him (an openRTS server only).
            if (net.openrts_server() && !net.owners_server() && !helping && !waiting) {
                ImGui::SameLine();
                const std::string label = std::string(tr("Ask to be the helper")) + "##ask" + std::to_string(p.user);
                if (ImGui::SmallButton(label.c_str())) net.ask_to_help(p.train);
            }
        } else {
            ImGui::TextUnformatted(trf("%s: on foot or the free camera, %s", p.nick.c_str(), distance_text(d).c_str()).c_str());
        }
        // The host (or an assistant host) makes another player an assistant
        // host: the same dispatcher powers (Track control, commands).
        if (net.dispatches() && !net.console()) {
            bool assistant = false;
            if (const auto& state = net.console_state()) {
                for (const auto& u : state->users) {
                    if (u.id != p.user) continue;
                    assistant = u.assistant;
                    break;
                }
            }
            ImGui::SameLine();
            const std::string label = std::string(tr("Assistant host")) + "##assistant" + std::to_string(p.user);
            if (ImGui::Checkbox(label.c_str(), &assistant))
                net.send_command("assistant \"" + p.nick + "\" " + (assistant ? "on" : "off"));
        }
    }
    if (!net.openrts_server() && !players.empty()) ImGui::TextDisabled("%s", tr("Helpers are possible on an openRTS server only."));
    // The driven train's states kept on this computer (every 30 s, a dated
    // one every 5 minutes): put back by hand.
    if (const auto kept = net.kept_states(trains); !kept.empty()) {
        ImGui::SeparatorText(tr("Your train's state"));
        static int chosen = 0;
        if (chosen >= static_cast<int>(kept.size())) chosen = 0;
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::BeginCombo("##kept_state", kept[static_cast<std::size_t>(chosen)].label.c_str())) {
            for (int i = 0; i < static_cast<int>(kept.size()); ++i)
                if (ImGui::Selectable(kept[static_cast<std::size_t>(i)].label.c_str(), i == chosen)) chosen = i;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("Put this state back"))) net.ask_restore(kept[static_cast<std::size_t>(chosen)].file);
        ImGui::TextDisabled("%s", tr("Kept on this computer every 30 s: the air, the devices, the locomotive DLLs."));
    }
    if (!net.helpers().empty()) {
        // Its other owners (no letting them go: it is theirs too), then the helpers.
        bool owners = false, helpers = false;
        for (const auto& h : net.helpers()) (h.owner ? owners : helpers) = true;
        if (owners) {
            ImGui::TextUnformatted(tr("Your train's other owners at its controls:"));
            for (const auto& h : net.helpers())
                if (h.owner) ImGui::BulletText("%s", h.nick.c_str());
        }
        if (helpers) ImGui::TextUnformatted(net.owners_server() ? tr("Guests aboard your train:") : tr("Your helpers:"));
        for (const auto& h : net.helpers()) {
            if (h.owner) continue;
            ImGui::BulletText("%s", h.nick.c_str());
            ImGui::SameLine();
            const std::string label = std::string(tr("Let go")) + "##drop" + std::to_string(h.user);
            if (ImGui::SmallButton(label.c_str())) net.drop_helper(h.user);
        }
    }
#else
    (void)net;
    (void)trains;
    (void)eye;
    (void)origin;
    (void)names;
#endif
    return changed;
}

void draw_state_offer(NetSession& net, const TrainView& trains) {
#ifdef OPENRTS_HAS_IMGUI
    if (!net.states_offered()) return;
    const auto kept = net.kept_states(trains);
    if (kept.empty()) {
        net.answer_states_offer(std::nullopt);
        return;
    }
    ImGui::SetNextWindowPos(ui::game_view().at(0.5f, 0.25f), ImGuiCond_Appearing, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.9f);
    ui::keep_in_game_view("###state_offer"); // in the map editor: inside the game's picture
    // What the choice does, said plainly (testers 2026-12-21: "put one
    // back?" read as a question about the server's state).
    if (ImGui::Begin(tr("Saved states of this train###state_offer"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 560.0f);
        ImGui::TextUnformatted(tr("You drove this train on this server before: its states were saved on this computer. Now it is as the "
                                  "server gave it. Put a saved state back over it?"));
        static int chosen = 0;
        if (chosen >= static_cast<int>(kept.size())) chosen = 0;
        ImGui::TextDisabled("%s", tr("Look at the pressures: a train kept braked comes back braked."));
        ImGui::PopTextWrapPos();
        if (ImGui::BeginListBox("##offered_states", ImVec2(560.0f, 0.0f))) {
            for (int i = 0; i < static_cast<int>(kept.size()); ++i)
                if (ImGui::Selectable(kept[static_cast<std::size_t>(i)].label.c_str(), i == chosen)) chosen = i;
            ImGui::EndListBox();
        }
        if (ImGui::Button(tr("Put the chosen state back"))) net.answer_states_offer(kept[static_cast<std::size_t>(chosen)].file);
        ImGui::SameLine();
        if (ImGui::Button(tr("No, keep it as the server gave it"))) net.answer_states_offer(std::nullopt);
    }
    ImGui::End();
#else
    (void)net;
    (void)trains;
#endif
}

void draw_helper_windows(NetSession& net) {
#ifdef OPENRTS_HAS_IMGUI
    if (net.asking().empty()) return;
    ImGui::SetNextWindowPos(ui::game_view().at(0.5f, 0.2f), ImGuiCond_Appearing, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.85f);
    ui::keep_in_game_view("###helper_ask"); // in the map editor: inside the game's picture
    if (ImGui::Begin(tr("Engineer's helper###helper_ask"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        // A copy: answering takes the player off the list.
        const auto asking = net.asking();
        for (const auto& a : asking) {
            ImGui::TextUnformatted(trf("%s asks to be your helper (train %s).", a.nick.c_str(), net.train_label(a.train).c_str()).c_str());
            const std::string take = std::string(tr("Take")) + "##take" + std::to_string(a.user);
            const std::string refuse = std::string(tr("Refuse")) + "##refuse" + std::to_string(a.user);
            if (ImGui::Button(take.c_str())) net.answer(a.user, true);
            ImGui::SameLine();
            if (ImGui::Button(refuse.c_str())) net.answer(a.user, false);
        }
    }
    ImGui::End();
#else
    (void)net;
#endif
}

} // namespace openrts::viewer
