// АРМ ДНЦ's line, the ГИД and the selector in work (line_desk.hpp).

#include <openrts/dispatch/line_desk.hpp>

#include <openrts/signalling/reasons.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <variant>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

namespace sg = signalling;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

Item text_item(std::string text, const Tone tone = Tone::normal) {
    Item it;
    it.kind = "text";
    it.text = std::move(text);
    it.tone = tone;
    return it;
}

Item button_item(std::string text, std::string action) {
    Item it;
    it.kind = "button";
    it.text = std::move(text);
    it.action = std::move(action);
    return it;
}

Item chip_item(std::string text, const Tone tone) {
    Item it;
    it.kind = "chip";
    it.text = std::move(text);
    it.tone = tone;
    return it;
}

Block text_block(std::string text, const bool dim = false, std::string font = {}) {
    Block b;
    b.kind = "text";
    b.text = std::move(text);
    b.dim = dim;
    b.font = std::move(font);
    return b;
}

Block row_block(std::vector<Item> items) {
    Block b;
    b.kind = "row";
    b.items = std::move(items);
    return b;
}

Block card(const Tone tone, std::string title, std::string text, std::vector<Item> buttons) {
    Block b;
    b.kind = "card";
    b.tone = tone;
    b.children.push_back(text_block(std::move(title), false, "bold"));
    if (!text.empty()) b.children.push_back(text_block(std::move(text)));
    if (!buttons.empty()) b.children.push_back(row_block(std::move(buttons)));
    return b;
}

// Who holds a station, in words.
std::string holder(const Client& client, const sg::StationState& s) {
    const auto& me = client.hello().you;
    switch (s.control) {
    case sg::Control::dc: return me.role == sg::Role::dnc ? tr("central control: you") : tr("central control: the DNC");
    case sg::Control::dsp:
        if (me.role == sg::Role::dsp && s.user == me.user) return tr("a DSP: you");
        return client.hello().simulator && !client.hello().people ? tr("a DSP (a bot)") : tr("a DSP");
    case sg::Control::nobody: break;
    }
    return tr("nobody: the automation");
}

bool pair_of(const std::string& text, std::size_t& a, std::size_t& b, int* c = nullptr) {
    char* end = nullptr;
    a = std::strtoull(text.c_str(), &end, 10);
    if (!end || *end != ':') return false;
    b = std::strtoull(end + 1, &end, 10);
    if (!c) return end && *end == 0;
    if (!end || *end != ':') return false;
    *c = static_cast<int>(std::strtol(end + 1, &end, 10));
    return end && *end == 0;
}

// Where a train's head is, in words: «Берёзово, путь 3», «перегон Берёзово — Липовая, путь I, 2-й блок-участок».
std::string place_of(const sg::Infrastructure& in, const sg::TrainMark& t) {
    if (t.sections.empty()) return {};
    const auto& s = in.at(t.sections.front());
    if (s.stretch != sg::StretchId::none) {
        const auto& stretch = in.at(s.stretch);
        const auto& track = stretch.tracks[s.stretch_track];
        const auto at = std::find(track.sections.begin(), track.sections.end(), t.sections.front());
        const int block = static_cast<int>(at - track.sections.begin()) + 1;
        return trf("stretch %s, track %s, block section %d", stretch.name.c_str(), track.name.c_str(), block);
    }
    if (s.station == sg::StationId::none) return s.name;
    if (!s.track.empty()) return trf("%s, track %s", in.at(s.station).name.c_str(), s.track.c_str());
    return trf("%s, section %s", in.at(s.station).name.c_str(), s.name.c_str());
}

diagram::TrainKind kind_of(const std::uint8_t kind) { return static_cast<diagram::TrainKind>(std::min<int>(kind, 4)); }

} // namespace

std::string line_window_name(const Client& client) { return trf("Line %s", client.hello().line.c_str()) + "###line"; }
std::string line_alerts_name() { return std::string(tr("Requests and alarms")) + "###line_alerts"; }
std::string line_trains_name() { return std::string(tr("Trains on the line")) + "###line_trains"; }
std::string line_journal_name() { return std::string(tr("The line's journal")) + "###line_journal"; }
std::string graph_window_name() { return std::string(tr("Train graph (ГИД)")) + "###graph"; }
std::string selector_window_name() { return std::string(tr("Selector")) + "###selector"; }

// ------------------------------------------------------------ the line

LineDesk::LineDesk(Client& client) : client_(client) {}

std::optional<sg::StationId> LineDesk::chosen_station() const {
    if (view_.selected.kind != LinePickKind::station) return std::nullopt;
    const auto id = client_.infra().station(view_.selected.key);
    if (id == sg::StationId::none) return std::nullopt;
    return id;
}

std::optional<std::pair<sg::StretchId, std::uint8_t>> LineDesk::chosen_track() const {
    if (view_.selected.kind != LinePickKind::track) return std::nullopt;
    const auto& in = client_.infra();
    const auto i = static_cast<std::size_t>(std::atoi(view_.selected.key.c_str()));
    if (i >= in.stretches.size()) return std::nullopt;
    const auto& tracks = in.stretches[i].tracks;
    for (std::size_t k = 0; k < tracks.size(); ++k)
        if (tracks[k].name == view_.selected.track) return std::pair{static_cast<sg::StretchId>(i), static_cast<std::uint8_t>(k)};
    return std::nullopt;
}

void LineDesk::send(sg::CommandBody body) {
    const auto id = client_.session.send(std::move(body));
    if (id == 0) {
        notice_ = tr("No link to the server: the command is not sent");
        notice_tone_ = Tone::error;
        notice_until_ = time_ + 6.0;
        return;
    }
    sent_.push_back(id);
}

void LineDesk::update() {
    for (const auto& reply : client_.replies) {
        const auto it = std::find(sent_.begin(), sent_.end(), reply.command);
        if (it == sent_.end()) continue;
        sent_.erase(it);
        if (reply.outcome == sg::Outcome::refused) {
            notice_ = trf("Refused: %s", sg::describe(reply.reasons, client_.infra(), &client_.state()).c_str());
            notice_tone_ = Tone::error;
            notice_until_ = time_ + 10.0;
        } else {
            notice_ = tr("The command is taken: see the line's journal");
            notice_tone_ = Tone::ok;
            notice_until_ = time_ + 4.0;
        }
    }
}

void LineDesk::build() {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    view_.stations.clear();
    view_.stretches.clear();
    status.clear();
    const auto& hello = client_.hello();
    if (hello.simulator && !hello.people) status.push_back({client_.link ? tr("Simulator: the link is up") : tr("Simulator: the link to the server is lost"), client_.link ? Tone::ok : Tone::error, false});
    else status.push_back({client_.link ? tr("Server: the link is up") : tr("Server: no link"), client_.link ? Tone::ok : Tone::error, false});
    status.push_back({tr("Role: DNC"), Tone::normal, false});
    if (!client_.mirror.valid) return;
    int dc = 0, dsp = 0, nobody = 0;
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        const auto& station = in.stations[i];
        const auto& s = st.stations[i];
        LineStation v;
        v.name = station.name;
        v.km = static_cast<double>(station.at_mm) / 1e6;
        // The chip says the control («ДСП: …», «ДЦ: …»); `who` is the person.
        const bool mine = s.user != 0 && s.user == hello.you.user;
        // A station of another dispatch section: seen, commanded by its own ДНЦ.
        const bool own = hello.you.answers_for(static_cast<sg::StationId>(i));
        if (!own) v.modes.push_back({tr("another section"), Tone::normal, ""});
        switch (s.control) {
        case sg::Control::dc:
            v.control = LineControl::dnc;
            if (hello.you.role == sg::Role::dnc && own) v.who = tr("you");
            ++dc;
            break;
        case sg::Control::dsp:
            v.control = LineControl::dsp;
            for (const auto& n : client_.voice.neighbours)
                if (n.station == static_cast<sg::StationId>(i) && n.who.user == s.user) v.who = n.who.name;
            if (hello.you.role == sg::Role::dsp && mine) v.who = tr("you");
            v.modes.push_back({tr("autonomous"), Tone::info, ""});
            ++dsp;
            break;
        case sg::Control::nobody:
            v.control = LineControl::automation; // nobody's: the server's automation sets its routes
            ++nobody;
            break;
        }
        int routes = 0;
        bool auto_working = false;
        for (const auto& inst : st.routes)
            if (in.at(inst.route).station == static_cast<sg::StationId>(i) && inst.phase != sg::Phase::waiting) {
                ++routes;
                auto_working = auto_working || inst.auto_working;
            }
        v.routes = routes;
        if (auto_working) v.modes.push_back({tr("auto working"), Tone::ok, ""});
        if (s.directive) v.request = tr("waits for «Принять»");
        else if (s.request_user != 0) v.request = tr("asks for control");
        v.nodata = !client_.link;
        // Its tracks, top to bottom as on its diagram.
        std::vector<std::pair<double, const sg::Track*>> tracks;
        for (const auto& t : station.tracks) {
            const auto& section = in.at(t.section);
            const double y = section.edges.empty() ? 0.0 : in.nodes[in.edges[section.edges.front()].a].y;
            tracks.emplace_back(y, &t);
        }
        std::stable_sort(tracks.begin(), tracks.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (const auto& [y, t] : tracks) {
            LineStationTrack track;
            track.name = t->number;
            track.main = !t->number.empty() && (t->number[0] == 'I' || t->number[0] == 'V' || t->number[0] == 'X');
            for (const auto& mark : st.trains)
                if (std::find(mark.sections.begin(), mark.sections.end(), t->section) != mark.sections.end())
                    track.trains.push_back({mark.number, kind_of(mark.kind), mark.dir, ""});
            track.occupied = track.trains.empty() && st.sections[ix(t->section)].occupancy != sg::Occupancy::free;
            v.tracks.push_back(std::move(track));
        }
        view_.stations.push_back(std::move(v));
    }
    // The stretch between each two neighbours.
    for (std::size_t i = 0; i + 1 < in.stations.size(); ++i) {
        LineStretch v;
        const auto id = in.stations[i].right;
        if (id == sg::StretchId::none) {
            view_.stretches.push_back(std::move(v));
            continue;
        }
        const auto& stretch = in.at(id);
        v.id = std::to_string(ix(id));
        v.km = static_cast<double>(in.stations[i + 1].at_mm - in.stations[i].at_mm) / 1e6;
        for (std::size_t k = stretch.tracks.size(); k-- > 0;) {
            const auto& track = stretch.tracks[k];
            const auto& t = st.stretches[ix(id)][k];
            LineStretchTrack row;
            row.name = track.name;
            row.dir = t.dir;
            row.normal_dir = track.normal_dir;
            row.nodata = !client_.link;
            v.blocks = static_cast<int>(track.sections.size());
            for (std::size_t b = 0; b < track.sections.size(); ++b) {
                const auto section = track.sections[b];
                const sg::TrainMark* train = nullptr;
                for (const auto& mark : st.trains)
                    if (!mark.sections.empty() && mark.sections.front() == section) train = &mark;
                if (train) row.trains.push_back({static_cast<int>(b), {train->number, kind_of(train->kind), train->dir, ""}});
                else if (st.sections[ix(section)].occupancy != sg::Occupancy::free) row.occupied.insert(static_cast<int>(b));
            }
            if (t.changing_until != 0) row.change = tr("the direction is changing");
            else if (t.asked != 0) row.change = trf("track %s: a change of direction is asked", track.name.c_str());
            v.tracks.push_back(std::move(row));
        }
        view_.stretches.push_back(std::move(v));
    }
    status.push_back({trf("Stations: central %d · DSP %d · nobody %d", dc, dsp, nobody), Tone::info, false});
    status.push_back({trf("Alarms: %d", alarms_), alarms_ > 0 ? Tone::warn : Tone::normal, true});
    std::string clock = trf("Game time %s", client_.time_text(client_.clock.tick).c_str());
    if (hello.simulator) clock += client_.clock.paused ? std::string(" · ") + tr("pause") : " · ×" + std::to_string(client_.clock.speed);
    status.push_back({std::move(clock), Tone::normal, true});
}

void LineDesk::act(const std::string& action) {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto after = [&](const std::string_view prefix) -> std::optional<std::string> {
        if (!action.starts_with(prefix)) return std::nullopt;
        return action.substr(prefix.size());
    };
    const auto station_at = [&](const std::string& text) -> std::optional<sg::StationId> {
        const auto i = static_cast<std::size_t>(std::atoi(text.c_str()));
        if (i >= in.stations.size()) return std::nullopt;
        return static_cast<sg::StationId>(i);
    };
    if (const auto name = after("line.open:station:")) {
        if (const auto id = in.station(*name); id != sg::StationId::none) open_station = id;
    } else if (const auto i = after("lined.open:")) {
        open_station = station_at(*i);
    } else if (const auto i2 = after("lined.take:")) {
        if (const auto id = station_at(*i2)) send(sg::Handover{*id, 0, sg::Role::dnc});
    } else if (const auto i3 = after("lined.give:")) {
        // As the button: a station is given to who asked for it, and to nobody when nobody did.
        if (const auto id = station_at(*i3); id && st.stations[ix(*id)].request_user != 0)
            send(sg::Handover{*id, st.stations[ix(*id)].request_user, sg::Role::dsp});
    } else if (const auto i4 = after("lined.decline:")) {
        if (const auto id = station_at(*i4)) send(sg::RequestControl{*id, false});
    } else if (const auto ids = after("lined.dir:")) {
        std::size_t s = 0, t = 0;
        if (pair_of(*ids, s, t) && s < in.stretches.size()) send(sg::ChangeDirection{static_cast<sg::StretchId>(s), static_cast<std::uint8_t>(t)});
    } else if (const auto ids2 = after("lined.consent:")) {
        std::size_t s = 0, t = 0;
        int on = 1;
        if (pair_of(*ids2, s, t, &on) && s < in.stretches.size()) send(sg::GiveConsent{static_cast<sg::StretchId>(s), static_cast<std::uint8_t>(t), on != 0});
    }
}

void LineDesk::perform(const std::string& action) {
    if (action.starts_with("line.select:station:")) {
        view_.selected = {LinePickKind::station, action.substr(20), {}};
    } else if (action.starts_with("line.select:track:")) {
        const std::string rest = action.substr(18);
        const auto colon = rest.find(':');
        if (colon != std::string::npos) view_.selected = {LinePickKind::track, rest.substr(0, colon), rest.substr(colon + 1)};
    } else {
        act(action);
    }
}

void LineDesk::draw(const Fonts& fonts, const double time, const bool bar) {
    time_ = time;
    build();
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const bool valid = client_.mirror.valid;
    Context context;
    context.fonts = &fonts;
    context.time = time;
    std::vector<std::string> actions;
    const auto note = [&](const char* text) {
        notice_ = text;
        notice_tone_ = Tone::warn;
        notice_until_ = time + 5.0;
    };

    // The command bar: each command acts on what is chosen on the line.
    if (bar) {
        bar_.commands.clear();
        const auto add = [&](const char* label, const char* sub) {
            Command c;
            c.label = label;
            c.sub = sub;
            c.disabled = !client_.link;
            bar_.commands.push_back(std::move(c));
        };
        add(tr("Open the station"), tr("a double click"));
        add(tr("Change of direction"), "F8");
        add(tr("Hand over control"), "F7");
        add(tr("Train graph"), "F4");
        add(tr("Selector"), "F6");
        const bool noticed = !notice_.empty() && time < notice_until_;
        bar_.mode = client_.link ? tr("Mode: the line") : tr("No link to the server");
        bar_.mode_tone = !client_.link ? Tone::error : noticed ? notice_tone_ : Tone::normal;
        bar_.mode_hint = noticed ? notice_ : std::string(tr("LMB chooses a station or a stretch's track; a double click on a station opens its diagram"));
        command_bar(bar_, fonts);
        int clicked = -1;
        for (std::size_t i = 0; i < bar_.commands.size(); ++i)
            if (bar_.commands[i].chosen) clicked = static_cast<int>(i);
        const auto& io = ImGui::GetIO();
        if (!io.WantTextInput && client_.link) {
            if (key_pressed(ImGuiKey_F8)) clicked = 1;
            if (key_pressed(ImGuiKey_F7)) clicked = 2;
            if (key_pressed(ImGuiKey_F4)) clicked = 3;
            if (key_pressed(ImGuiKey_F6)) clicked = 4;
        }
        if (clicked == 0) {
            if (const auto id = chosen_station()) open_station = *id;
            else note(tr("Choose a station on the line first"));
        } else if (clicked == 1) {
            if (const auto t = chosen_track()) send(sg::ChangeDirection{t->first, t->second});
            else note(tr("Choose a track of a stretch on the line first"));
        } else if (clicked == 2) {
            if (const auto id = chosen_station(); id && valid && !client_.hello().you.answers_for(*id)) {
                note(tr("The station is in another dispatch section: its own DNC commands it"));
            } else if (id && valid) {
                const auto& s = st.stations[ix(*id)];
                if (s.request_user != 0) send(sg::Handover{*id, s.request_user, sg::Role::dsp});
                else if (s.control != sg::Control::dc) send(sg::Handover{*id, 0, sg::Role::dnc});
                else note(tr("The station is under central control already; it goes to a DSP when he asks for it"));
            } else {
                note(tr("Choose a station on the line first"));
            }
        } else if (clicked == 3) {
            graph_asked = true;
        } else if (clicked == 4) {
            selector_asked = true;
        }
    }

    // The line.
    if (ImGui::Begin(line_window_name(client_).c_str(), nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        std::vector<Item> tools(3);
        tools[0].kind = "toggle";
        tools[0].text = tr("Train numbers");
        tools[0].on = view_.train_numbers;
        tools[0].action = "line.show:numbers";
        tools[1].kind = "toggle";
        tools[1].text = tr("Block signals' lights");
        tools[1].on = view_.block_signals;
        tools[1].action = "line.show:signals";
        tools[2].kind = "combo";
        tools[2].text = view_.zoom <= 1.01f ? std::string(tr("Scale: the window")) : trf("Scale: %d %%", static_cast<int>(std::lround(view_.zoom * 100.0f)));
        tools[2].options = {tr("Scale: the window"), trf("Scale: %d %%", 150), trf("Scale: %d %%", 200)};
        tools[2].width = 176.0f;
        tools[2].action = "line.zoom";
        draw_items(tools, context);
        const float legend = line_legend_height(6, ImGui::GetContentRegionAvail().x) + ImGui::GetStyle().ItemSpacing.y;
        draw_line(view_, context, {0.0f, std::max(120.0f, ImGui::GetContentRegionAvail().y - legend)});
        draw_line_legend(context, 6, +1);
    }
    ImGui::End();
    actions.insert(actions.end(), context.actions.begin(), context.actions.end());
    context.actions.clear();

    // Requests and alarms; what is chosen, with its commands.
    alarms_ = 0;
    std::vector<Block> cards;
    if (valid) {
        if (const auto id = chosen_station()) {
            const auto& s = st.stations[ix(*id)];
            const std::string i = std::to_string(ix(*id));
            std::vector<Item> buttons{button_item(tr("Open its diagram"), "lined.open:" + i)};
            const bool own = client_.hello().you.answers_for(*id);
            if (!own) {
                // Another section's: its diagram opens, its commands are its own ДНЦ's.
            } else if (s.request_user != 0) {
                buttons.push_back(button_item(tr("Hand it over to the DSP"), "lined.give:" + i));
                buttons.push_back(button_item(tr("Decline the request"), "lined.decline:" + i));
            } else if (s.control != sg::Control::dc) {
                buttons.push_back(button_item(tr("Take it under central control"), "lined.take:" + i));
            }
            cards.push_back(card(Tone::info, trf("Chosen: station %s", in.at(*id).name.c_str()),
                                 own ? trf("Controlled by: %s", holder(client_, s).c_str())
                                     : trf("Controlled by: %s. Another dispatch section: its own DNC commands it.", holder(client_, s).c_str()),
                                 std::move(buttons)));
        } else if (const auto t = chosen_track()) {
            const auto& stretch = in.at(t->first);
            const auto& state = st.stretches[ix(t->first)][t->second];
            const auto to = state.dir > 0 ? stretch.b : stretch.a;
            const std::string ids = std::to_string(ix(t->first)) + ":" + std::to_string(t->second);
            cards.push_back(card(Tone::info, trf("Chosen: stretch %s, track %s", stretch.name.c_str(), stretch.tracks[t->second].name.c_str()),
                                 to == sg::StationId::none ? std::string(tr("Direction: to the line's end")) : trf("Direction: towards %s", in.at(to).name.c_str()),
                                 {button_item(tr("Change its direction"), "lined.dir:" + ids)}));
        }
        for (std::size_t i = 0; i < in.stations.size(); ++i) {
            const auto& s = st.stations[i];
            const std::string n = std::to_string(i);
            // Another section's requests are its own ДНЦ's to answer.
            if (!client_.hello().you.answers_for(static_cast<sg::StationId>(i))) continue;
            if (s.directive) {
                cards.push_back(card(Tone::info, trf("%s: a directive waits for «Принять»", in.stations[i].name.c_str()),
                                     s.directive_to == sg::Control::dsp ? tr("The station goes to its DSP when he accepts it.") : tr("The station goes back to central control when its DSP accepts it."),
                                     {}));
                ++alarms_;
            } else if (s.request_user != 0) {
                cards.push_back(card(Tone::warn, trf("%s: a DSP asks for control", in.stations[i].name.c_str()),
                                     tr("«Передать» gives him the station by a directive; he takes it with «Принять»."),
                                     {button_item(tr("Hand it over to the DSP"), "lined.give:" + n), button_item(tr("Decline the request"), "lined.decline:" + n)}));
                ++alarms_;
            }
        }
        for (std::size_t s = 0; s < in.stretches.size(); ++s)
            for (std::size_t k = 0; k < in.stretches[s].tracks.size(); ++k) {
                const auto& t = st.stretches[s][k];
                if (t.asked == 0 || t.changing_until != 0) continue;
                const auto sender = t.dir > 0 ? in.stretches[s].a : in.stretches[s].b;
                const std::string ids = std::to_string(s) + ":" + std::to_string(k);
                std::vector<Item> buttons;
                if (sender != sg::StationId::none && client_.commands(sender)) {
                    buttons.push_back(button_item(tr("Give consent"), "lined.consent:" + ids + ":1"));
                    buttons.push_back(button_item(tr("Refuse the consent"), "lined.consent:" + ids + ":0"));
                }
                cards.push_back(card(Tone::warn, trf("%s, track %s: a change of direction is asked", in.stretches[s].name.c_str(), in.stretches[s].tracks[k].name.c_str()),
                                     sender == sg::StationId::none ? std::string() : trf("It waits for the consent of %s.", in.at(sender).name.c_str()), std::move(buttons)));
                ++alarms_;
            }
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            const auto& w = st.switches[i];
            if (!w.run_through && w.position != sg::Position::lost) continue;
            cards.push_back(card(Tone::error, trf("%s: switch %s has no control", in.at(in.switches[i].station).name.c_str(), in.switches[i].number.c_str()),
                                 w.run_through ? tr("It was trailed against its position; routes over it do not set until it is repaired.") : tr("Its position is not reported; routes over it do not set."), {}));
            ++alarms_;
        }
        for (std::size_t i = 0; i < in.signals.size(); ++i) {
            if (st.signals[i].fault == sg::LampFault::none) continue;
            const auto& g = in.signals[i];
            cards.push_back(card(Tone::error, trf("%s: signal %s, a lamp has burnt out", g.station == sg::StationId::none ? "" : in.at(g.station).name.c_str(), g.name.c_str()),
                                 st.signals[i].fault == sg::LampFault::red ? tr("The red lamp: the signal is dark when closed.") : tr("A permissive lamp: the signal does not open."), {}));
            ++alarms_;
        }
    }
    if (ImGui::Begin((trf("Requests and alarms (%d)", alarms_) + "###line_alerts").c_str())) {
        if (!valid) ui::wrapped_hint(tr("No data yet."));
        else if (cards.empty()) ui::wrapped_hint(tr("No requests and no alarms. Choose a station or a stretch's track on the line to see its commands here."));
        draw_blocks(cards, context);
    }
    ImGui::End();
    actions.insert(actions.end(), context.actions.begin(), context.actions.end());
    context.actions.clear();

    // The trains, then the stretches.
    if (ImGui::Begin((trf("Trains on the line (%d)", valid ? static_cast<int>(st.trains.size()) : 0) + "###line_trains").c_str())) {
        if (valid && ImGui::BeginTable("##trains", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, {0.0f, std::max(80.0f, ImGui::GetContentRegionAvail().y * 0.6f)})) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("Train"), ImGuiTableColumnFlags_WidthFixed, 96.0f);
            ImGui::TableSetupColumn(tr("Where it is now"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(tr("State (a train's)"), ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableHeadersRow();
            for (const auto& t : st.trains) {
                ImGui::TableNextRow(ImGuiTableRowFlags_None, 26.0f);
                ImGui::TableNextColumn();
                ImGui::PushID(t.number.c_str());
                if (ImGui::Selectable("##row", view_.selected_train == t.number, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, {0.0f, 22.0f}))
                    view_.selected_train = t.number;
                ImGui::PopID();
                ImGui::SameLine(0.0f, 0.0f);
                diagram::TrainTag tag;
                tag.number = t.number;
                tag.dir = t.dir;
                tag.kind = kind_of(t.kind);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const auto box = diagram::draw_train_badge(ImGui::GetWindowDrawList(), {p.x, p.y + 2.0f}, tag, nullptr, 14.0f, IM_COL32(12, 13, 16, 255), false, true);
                ImGui::Dummy({box.GetWidth(), box.GetHeight()});
                ImGui::TableNextColumn();
                ui::wrapped_text(place_of(in, t).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(t.standing ? tr("stands") : tr("runs"));
            }
            ImGui::EndTable();
        }
        if (valid && ImGui::BeginTable("##stretches", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn(tr("Stretch"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(tr("Track I"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(tr("Track II"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (std::size_t s = 0; s < in.stretches.size(); ++s) {
                const auto& stretch = in.stretches[s];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(stretch.name.c_str());
                for (std::size_t k = 0; k < 2; ++k) {
                    ImGui::TableNextColumn();
                    if (k >= stretch.tracks.size()) continue;
                    const auto& t = st.stretches[s][k];
                    int busy = 0;
                    for (const auto section : stretch.tracks[k].sections) busy += st.sections[ix(section)].occupancy != sg::Occupancy::free ? 1 : 0;
                    const auto to = t.dir > 0 ? stretch.b : stretch.a;
                    std::string text = to == sg::StationId::none ? std::string(tr("to the line's end")) : trf("towards %s", in.at(to).name.c_str());
                    text += busy > 0 ? trf("; occupied %d of %d", busy, static_cast<int>(stretch.tracks[k].sections.size())) : std::string("; ") + tr("free");
                    const bool pending = t.asked != 0 || t.changing_until != 0;
                    if (pending) text += std::string("; ") + (t.changing_until != 0 ? tr("the direction is changing") : tr("a change waits for consent"));
                    ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(pending ? Tone::warn : Tone::normal));
                    ui::wrapped_text(text.c_str());
                    ImGui::PopStyleColor();
                }
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();

    // The line's journal: every station's lines.
    if (ImGui::Begin(line_journal_name().c_str())) {
        if (ImGui::BeginTable("##journal", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("Time"), ImGuiTableColumnFlags_WidthFixed, 72.0f);
            ImGui::TableSetupColumn(tr("Station"), ImGuiTableColumnFlags_WidthFixed, 96.0f);
            ImGui::TableSetupColumn(tr("Event"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            int rows = 0;
            for (auto it = client_.journal.rbegin(); it != client_.journal.rend() && rows < 400; ++it, ++rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(client_.time_text(it->tick).c_str());
                ImGui::TableNextColumn();
                if (it->station != sg::StationId::none) ImGui::TextUnformatted(in.at(it->station).name.c_str());
                ImGui::TableNextColumn();
                const Tone tone = it->kind == sg::JournalKind::refusal ? Tone::error
                                  : it->kind == sg::JournalKind::alarm || it->kind == sg::JournalKind::bell ? Tone::warn
                                  : it->kind == sg::JournalKind::responsible ? Tone::callout : Tone::normal;
                ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(tone));
                ui::wrapped_text(it->text.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();

    for (const auto& action : actions) act(action);
}

// ------------------------------------------------------------ the ГИД

GraphDesk::GraphDesk(Client& client) : client_(client) {
    view_.show_plan = false;
    view_.show_forecast = false;
}

void GraphDesk::build() {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const double start = static_cast<double>(client_.hello().start_s) / 60.0;
    const auto minutes = [&](const sg::Tick tick) { return start + static_cast<double>(tick) / (60.0 * sg::ticks_per_second); };
    const double now = minutes(client_.clock.tick);

    // The stations (one opened by the dispatcher stays so).
    std::map<std::string, bool, std::less<>> opened;
    for (const auto& s : view_.stations) opened[s.name] = s.opened;
    view_.stations.clear();
    mini_.stations.clear();
    mini_.blocks.clear();
    mini_.trains.clear();
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        const auto& station = in.stations[i];
        GraphStation g;
        g.name = station.name;
        g.km = static_cast<double>(station.at_mm) / 1e6;
        std::vector<std::pair<double, std::string>> tracks;
        for (const auto& t : station.tracks) {
            const auto& section = in.at(t.section);
            tracks.emplace_back(section.edges.empty() ? 0.0 : in.nodes[in.edges[section.edges.front()].a].y, t.number);
        }
        std::stable_sort(tracks.begin(), tracks.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (auto& t : tracks) g.tracks.push_back(std::move(t.second));
        g.opened = opened[g.name];
        if (client_.mirror.valid) {
            switch (st.stations[i].control) {
            case sg::Control::dc:
                g.control = tr("ДЦ (a station's control)");
                g.control_tone = Tone::callout;
                break;
            case sg::Control::dsp:
                g.control = tr("ДСП (a station's control)");
                g.control_tone = Tone::info;
                break;
            case sg::Control::nobody:
                g.control = tr("nobody (a station's control)");
                g.control_tone = Tone::warn;
                break;
            }
        }
        mini_.stations.push_back(g);
        if (i + 1 < in.stations.size()) {
            const auto id = station.right;
            mini_.blocks.push_back(id == sg::StretchId::none || in.at(id).tracks.empty() ? 1 : static_cast<int>(in.at(id).tracks.front().sections.size()));
        }
        view_.stations.push_back(std::move(g));
    }

    // The threads: what each train did, in the order it happened. Straight
    // from station to station, as a ГИД draws them (testers, 2026-12-18): a
    // block signal passed on a stretch is no point of its own, save a train's
    // latest event, so that its thread reaches where it has got to. A stop on
    // a stretch stays.
    view_.trains.clear();
    std::vector<int> kind_of; // each thread's train kind, as its events have it
    std::vector<std::vector<const sg::GraphEvent*>> events_of; // and its train's events, for its card's schedule
    std::vector<sg::TrainId> train_of;
    std::map<std::uint64_t, std::size_t> index;
    std::map<std::uint64_t, std::size_t> latest;
    for (std::size_t k = 0; k < client_.graph.size(); ++k) latest[static_cast<std::uint64_t>(client_.graph[k].train)] = k;
    for (std::size_t k = 0; k < client_.graph.size(); ++k) {
        const auto& e = client_.graph[k];
        const auto key = static_cast<std::uint64_t>(e.train);
        auto at = index.find(key);
        if (at == index.end()) {
            GraphTrain train;
            train.number = e.number;
            const char* kinds[] = {"passenger", "", "suburban", "locomotive", ""};
            train.kind = kinds[std::min<int>(e.train_kind, 4)];
            at = index.emplace(key, view_.trains.size()).first;
            view_.trains.push_back(std::move(train));
            kind_of.push_back(e.train_kind);
            events_of.emplace_back();
            train_of.push_back(e.train);
        }
        const std::size_t thread = at->second;
        events_of[thread].push_back(&e);
        view_.trains[thread].number = e.number; // the number it has now (a ДНЦ may have given another)
        // A train that left the line and comes back (a real route's track has gaps) begins a thread anew.
        if (e.kind == sg::GraphEvent::Kind::left) index.erase(at);
        // Shunting is not drawn on a ГИД (testers, 2026-12-18): the unit keeps its
        // entry (the line view beside shows it) but gets no thread.
        if (e.train_kind == 3) continue;
        if (e.kind == sg::GraphEvent::Kind::passed && e.station == sg::StationId::none && latest[key] != k) continue;
        GraphPoint p;
        p.time = minutes(e.tick);
        if (e.station != sg::StationId::none) {
            p.station = in.at(e.station).name;
            p.track = e.track;
        } else {
            p.km = static_cast<double>(e.at_mm) / 1e6;
        }
        view_.trains[thread].actual.push_back(std::move(p));
    }
    // And where each is now: its thread runs to «сейчас».
    if (client_.mirror.valid)
        for (const auto& mark : st.trains) {
            const auto at = index.find(static_cast<std::uint64_t>(mark.id));
            if (at == index.end() || mark.sections.empty()) continue;
            auto& thread = view_.trains[at->second].actual;
            const auto& section = in.at(mark.sections.front());
            GraphPoint p;
            p.time = now;
            GraphMiniTrain m;
            m.number = mark.number;
            m.kind = view_.trains[at->second].kind;
            if (section.stretch == sg::StretchId::none && section.station != sg::StationId::none) {
                p.station = in.at(section.station).name;
                p.track = section.track;
                m.station = p.station;
                m.track = section.track.empty() ? section.name : section.track;
                // Only while it stands there: a running train's next point is its next event.
                if (mark.kind != 3 && mark.standing && !thread.empty() && thread.back().station == p.station) thread.push_back(p);
            } else if (section.stretch != sg::StretchId::none) {
                const auto& stretch = in.at(section.stretch);
                const auto& track = stretch.tracks[section.stretch_track];
                const auto found = std::find(track.sections.begin(), track.sections.end(), mark.sections.front());
                m.block = static_cast<int>(found - track.sections.begin());
                m.track = track.name;
                if (stretch.a != sg::StationId::none && stretch.b != sg::StationId::none) m.stretch = static_cast<int>(ix(stretch.a));
            }
            if (m.stretch >= 0 || !m.station.empty()) mini_.trains.push_back(std::move(m));
        }

    // The session's timetable (the trainer's): each train's normative thread, the forecast of those
    // that run, and the trains that are not on the line yet with their plan alone.
    std::vector<char> waits(view_.trains.size(), 0);
    double plan_end = 0.0;
    if (!client_.timetable.empty() && !planned_) {
        planned_ = true;
        view_.show_plan = true;
        view_.show_forecast = true;
    }
    {
        const auto thread_of = [&](const std::vector<sg::PlannedStop>& stops) {
            GraphThread thread;
            for (const auto& s : stops) {
                if (s.station == sg::StationId::none || ix(s.station) >= in.stations.size()) continue;
                for (const auto t : {s.arrival_s, s.departure_s}) {
                    if (t < 0) continue;
                    GraphPoint p;
                    p.time = start + static_cast<double>(t) / 60.0;
                    p.station = in.at(s.station).name;
                    thread.push_back(std::move(p));
                }
            }
            return thread;
        };
        const std::size_t threads = view_.trains.size();
        for (const auto& t : client_.timetable) {
            std::size_t thread = threads;
            for (std::size_t k = threads; k-- > 0;)
                if (view_.trains[k].number == t.number) {
                    thread = k;
                    break;
                }
            if (thread == threads) {
                if (t.state != TimetableTrain::State::waits) continue;
                GraphTrain train;
                train.number = t.number;
                const char* kinds[] = {"passenger", "", "suburban", "locomotive", ""};
                train.kind = kinds[std::min<int>(t.kind, 4)];
                thread = view_.trains.size();
                view_.trains.push_back(std::move(train));
                kind_of.push_back(t.kind);
                events_of.emplace_back();
                train_of.push_back(sg::TrainId::none);
                waits.push_back(1);
            }
            auto& train = view_.trains[thread];
            train.plan = thread_of(t.plan);
            if (!train.plan.empty()) plan_end = std::max(plan_end, train.plan.back().time);
            if (!t.forecast.empty()) {
                train.forecast = thread_of(t.forecast);
                // From where its own thread ends.
                if (!train.actual.empty() && !train.forecast.empty()) train.forecast.insert(train.forecast.begin(), train.actual.back());
            }
        }
    }
    // The forecast alarms.
    view_.alarms.clear();
    alarm_words_.clear();
    for (const auto& a : client_.timetable_alarms) {
        if (a.station == sg::StationId::none || ix(a.station) >= in.stations.size()) continue;
        GraphAlarm alarm;
        alarm.at.time = start + static_cast<double>(a.at_s) / 60.0;
        alarm.at.station = in.at(a.station).name;
        alarm.text = a.text;
        view_.alarms.push_back(std::move(alarm));
        alarm_words_.push_back(a.whole);
    }

    // The marks.
    view_.signs.clear();
    for (const auto& mark : client_.marks) {
        GraphSign sign;
        sign.id = std::to_string(mark.id);
        sign.at.time = minutes(mark.tick);
        if (mark.station != sg::StationId::none && ix(mark.station) < in.stations.size()) {
            sign.at.station = in.at(mark.station).name;
            sign.at.track = mark.track;
        } else {
            sign.at.km = static_cast<double>(mark.at_mm) / 1e6;
        }
        const auto whole_minutes = [](const double seconds) { return static_cast<int>(std::max(1.0, std::floor(seconds / 60.0))); };
        switch (mark.kind) {
        case sg::GraphMark::Kind::text:
            sign.kind = "text";
            sign.text = mark.number.empty() ? mark.text : mark.number + ": " + mark.text;
            break;
        case sg::GraphMark::Kind::held: {
            sign.kind = "held";
            if (mark.until != 0) sign.until = minutes(mark.until);
            const double stood = ((mark.until != 0 ? minutes(mark.until) : now) - sign.at.time) * 60.0;
            sign.text = stood < 60.0 ? trf("at %s · %d s", mark.text.c_str(), static_cast<int>(std::max(0.0, stood)))
                                     : trf("at %s · %d min", mark.text.c_str(), whole_minutes(stood));
            break;
        }
        case sg::GraphMark::Kind::overtime:
            sign.kind = "overtime";
            sign.text = trf("+%d min", whole_minutes(static_cast<double>(mark.seconds) - static_cast<double>(mark.norm)));
            break;
        }
        sign.card = mark_card(mark);
        view_.signs.push_back(std::move(sign));
    }
    view_.hint = view_.edit ? tr("Edit by mouse: click the graph to put a mark, click a mark to read it or take it off") : "";
    view_.hint_tone = Tone::callout;

    view_.now = now;
    view_.day_begin = std::floor(start / 60.0) * 60.0;
    view_.day_end = std::max(view_.day_begin + 180.0, std::ceil((now + 30.0) / 60.0) * 60.0);
    // The plan ahead can be looked at: to its end, a day at most.
    if (plan_end > 0.0) view_.day_end = std::max(view_.day_end, std::min(std::ceil(plan_end / 60.0) * 60.0, view_.day_begin + 24.0 * 60.0));
    if (follow_) {
        view_.end = now + span_ * 0.25;
        view_.begin = view_.end - span_;
    }
    // Each thread's card, for the pointer over it: a thread of the past (its train left, another
    // thread has the number now) says only what it was.
    {
        std::vector<char> live(view_.trains.size(), 0);
        for (const auto& [train, thread] : index) live[thread] = 1;
        for (std::size_t i = 0; i < view_.trains.size(); ++i) {
            auto& train = view_.trains[i];
            TrainCard card;
            if (live[i]) {
                card = train_card(client_, train.number, kind_of[i], false);
            } else if (waits[i]) {
                card.title = trf("Train %s", train.number.c_str());
                const char* kinds[] = {tr("passenger"), tr("freight"), tr("suburban"), tr("shunting (a train)"), tr("other (a train)")};
                card.rows.emplace_back(tr("Kind"), kinds[std::min(kind_of[i], 4)]);
                card.rows.emplace_back(tr("Now"), tr("by its timetable, not on the line yet"));
            } else {
                card.title = trf("Train %s", train.number.c_str());
                const char* kinds[] = {tr("passenger"), tr("freight"), tr("suburban"), tr("shunting (a train)"), tr("other (a train)")};
                card.rows.emplace_back(tr("Kind"), kinds[std::min(kind_of[i], 4)]);
                card.rows.emplace_back(tr("Now"), tr("no more on the line"));
            }
            train.card_title = std::move(card.title);
            train.card = std::move(card.rows);
            // The schedule is the thread's own: what its train did while this thread ran.
            if (kind_of[i] != 3) train.schedule = train_schedule(client_, events_of[i], train_of[i], train.number);
        }
    }
    view_.selected = card_ != 0 ? "mark:" + std::to_string(card_) : selected_train.empty() ? std::string() : "train:" + selected_train;
    mini_.selected = selected_train;
}

void GraphDesk::draw(const Fonts& fonts, const double time) {
    build();
    if (!ImGui::Begin(graph_window_name().c_str(), nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }
    Context context;
    context.fonts = &fonts;
    context.time = time;
    const double begin = view_.begin;
    const double end = view_.end;
    draw_graph_tools(view_, context);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float mini_w = avail.x > 1000.0f ? 330.0f : 0.0f;
    const float legend = graph_legend_height(view_, avail.x);
    const float h = std::max(160.0f, avail.y - legend - ImGui::GetStyle().ItemSpacing.y);
    draw_graph(view_, context, {avail.x - mini_w - (mini_w > 0.0f ? ImGui::GetStyle().ItemSpacing.x : 0.0f), h});
    if (mini_w > 0.0f) {
        // On the graph's own rows: each station's plate on its line, scrolled with it, at every height.
        ImGui::SameLine();
        draw_graph_mini(mini_, context, {mini_w, h}, &view_);
    }
    draw_graph_legend(view_, context);
    for (const auto& action : context.actions) {
        if (action == "graph.now") {
            follow_ = true;
        } else if (action.starts_with("graph.select:train:")) {
            selected_train = action.substr(19);
            sheet_ = selected_train;
        } else if (action.starts_with("graph.select:alarm:")) {
            // A forecast alarm clicked: its words in full.
            const auto n = std::strtoull(action.c_str() + 19, nullptr, 10);
            if (n < alarm_words_.size()) {
                note_title = tr("A mark on the graph");
                note = alarm_words_[n];
                ++note_serial;
            }
        } else if (action.starts_with("graph.select:station:")) {
            show_station(action.substr(21));
        } else if (action == "graph.mark.at" && view_.pick) {
            asking_ = std::move(view_.pick);
            view_.pick.reset();
            ask_open_ = false;
        } else if (action.starts_with("graph.mark:")) {
            card_ = std::strtoull(action.c_str() + 11, nullptr, 10);
            card_open_ = false;
            for (const auto& mark : client_.marks)
                if (mark.id == card_) {
                    note_title = tr("A mark on the graph");
                    note = mark_card(mark);
                    ++note_serial;
                }
        }
    }
    mark_windows();
    ImGui::End();
    draw_sheet(fonts);
    // The dispatcher has moved the time himself: it stays where he put it until «К „сейчас“».
    if (view_.begin != begin || view_.end != end) {
        span_ = std::clamp(view_.end - view_.begin, 10.0, 24.0 * 60.0);
        follow_ = false;
    }
}

// A train's card (a click on its thread), laid out as a real ГИД's: rows of labels over their values,
// the latest operation and the source red and green as there, then its tabs. What the server does not
// tell is «—».
void GraphDesk::draw_sheet(const Fonts& fonts) {
    if (sheet_.empty()) return;
    bool open = true;
    ImGui::SetNextWindowSize({880.0f, 560.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(1.0f); // over the graph: its threads must not show through
    const std::string title = trf("Train card %s", sheet_.c_str()) + "###train_sheet";
    if (ImGui::Begin(title.c_str(), &open)) {
        const TrainSheet s = train_sheet(client_, sheet_);
        const auto dash = [](const std::string& v) { return v.empty() ? std::string("\xE2\x80\x94") : v; };
        const auto count = [](const int n) { return n > 0 ? std::to_string(n) : std::string(); };
        const ImU32 red = tone_colour(Tone::error), green = tone_colour(Tone::ok), plain = ImGui::GetColorU32(ImGuiCol_Text);
        struct Cell {
            const char* label;
            std::string value;
            ImU32 colour;
        };
        const auto columns = [&](const char* id, const std::vector<Cell>& cells) {
            if (!ImGui::BeginTable(id, static_cast<int>(cells.size()), ImGuiTableFlags_SizingStretchProp)) return;
            ImGui::TableNextRow();
            for (const auto& c : cells) {
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
                ui::wrapped_text(c.label);
                ImGui::PopStyleColor();
            }
            ImGui::TableNextRow();
            for (const auto& c : cells) {
                ImGui::TableNextColumn();
                if (fonts.title) ImGui::PushFont(fonts.title);
                ImGui::PushStyleColor(ImGuiCol_Text, c.colour);
                ui::wrapped_text(dash(c.value).c_str());
                ImGui::PopStyleColor();
                if (fonts.title) ImGui::PopFont();
            }
            ImGui::EndTable();
        };
        if (!s.here) ImGui::TextDisabled("%s", tr("no more on the line"));
        columns("##op", {{tr("Number (a train card's column)"), s.number, red},
                         {tr("Signs (a train card's column)"), {}, red},
                         {tr("Index (a train card's column)"), {}, red},
                         {tr("Operation (a train card's column)"), s.operation, red},
                         {tr("Station (a train card's column)"), s.station, red},
                         {tr("Time (a train card's column)"), s.time, red},
                         {tr("Track (a train card's column)"), s.track, red},
                         {tr("Park (a train card's column)"), {}, red}});
        std::string late;
        if (s.late_min) {
            const int m = std::abs(*s.late_min);
            char text[24];
            std::snprintf(text, sizeof text, "%s%d:%02d", *s.late_min < 0 ? "\xE2\x88\x92" : "+", m / 60, m % 60);
            late = text;
        }
        std::string source;
        for (const auto& part : {s.from, s.now, s.to}) {
            if (part.empty() || (!source.empty() && source.ends_with(part))) continue;
            source += (source.empty() ? "" : " \xE2\x86\x92 ") + part;
        }
        columns("##norm", {{tr("Normative graph"), s.plan_time, green},
                           {tr("Deviation (a train card's column)"), late, s.late_min && *s.late_min > 0 ? red : green},
                           {tr("Source (a train card's column)"), source, green}});
        const auto& f = s.facts;
        std::string per_axle;
        if (s.told && f.mass_t > 0 && f.axles > 0) {
            char text[24];
            std::snprintf(text, sizeof text, "%.2f", static_cast<double>(f.mass_t) / f.axles);
            per_axle = text;
            if (ui::ui_language() == ui::UiLanguage::russian)
                for (char& c : per_axle)
                    if (c == '.') c = ',';
        }
        const int cars = s.told && f.cars > f.engines ? f.cars - f.engines : 0;
        const std::string passenger = s.kind == 0 ? count(cars) : s.kind == 2 && s.told ? count(f.cars) : std::string();
        // A conventional car is 14 m: what the tracks' lengths are counted in.
        columns("##what", {{tr("Mass, t (a train card's column)"), s.told ? count(f.mass_t) : std::string(), red},
                           {tr("Length, conventional cars (a train card's column)"), s.told && f.length_m > 0 ? count((f.length_m + 13) / 14) : std::string(), red},
                           {tr("Length, m (a train card's column)"), s.told ? count(f.length_m) : std::string(), red},
                           {tr("Cars (a train card's column)"), count(cars), red},
                           {tr("Passenger cars (a train card's column)"), passenger, red},
                           {tr("Axles (a train card's column)"), s.told ? count(f.axles) : std::string(), green},
                           {tr("Tonnes per axle (a train card's column)"), per_axle, green}});
        std::string driver;
        if (s.told && s.here) switch (f.who) {
            case TrainFacts::Who::server: driver = tr("the server"); break;
            case TrainFacts::Who::player: driver = f.driver; break;
            case TrainFacts::Who::nobody: driver = tr("nobody (a train)"); break;
            case TrainFacts::Who::trainer: driver = tr("the trainer (drives a train)"); break;
            case TrainFacts::Who::unknown: break;
            }
        columns("##loco", {{tr("Series, number (a train card's column)"), s.told ? f.loco : std::string(), plain},
                           {tr("With traction (a train card's column)"), s.told ? count(f.engines) : std::string(), plain},
                           {tr("Driver (a train card's column)"), driver, plain},
                           {tr("Speed, km/h (a train card's column)"), s.told && s.here && f.speed_kmh >= 0 ? std::to_string(f.speed_kmh) : std::string(), green},
                           {tr("Stretch's track (a train card's column)"), s.stretch_track, plain}});
        ImGui::Separator();
        const auto rows = [&](const char* id, const std::vector<std::pair<const char*, std::string>>& list) {
            if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
            for (const auto& [label, value] : list) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ui::wrapped_text(label);
                ImGui::TableNextColumn();
                ui::wrapped_text(dash(value).c_str());
            }
            ImGui::EndTable();
        };
        if (ImGui::BeginTabBar("##sheet_tabs")) {
            if (ImGui::BeginTabItem(tr("Schedule (a train card's tab)"))) {
                const auto titles = schedule_titles();
                // Each column as wide as its title and cells, the table scrolled sideways.
                if (ImGui::BeginTable("##sheet_schedule", 9, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                                                                ImGuiTableFlags_SizingFixedFit)) {
                    ImGui::TableSetupScrollFreeze(1, 1);
                    for (const auto* t : titles) ImGui::TableSetupColumn(t);
                    ImGui::TableHeadersRow();
                    for (const auto& r : s.schedule) {
                        ImGui::TableNextRow();
                        for (std::size_t i = 0; i < r.size(); ++i) {
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(i == 8 ? r[i].c_str() : dash(r[i]).c_str());
                        }
                    }
                    ImGui::EndTable();
                }
                if (s.schedule.empty()) ImGui::TextDisabled("\xE2\x80\x94");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(tr("Locomotive (a train card's tab)"))) {
                rows("##sheet_loco", {{tr("Series, number (a train card's column)"), s.told ? f.loco : std::string()},
                                      {tr("With traction (a train card's column)"), s.told ? count(f.engines) : std::string()},
                                      {tr("Driver (a train card's column)"), driver},
                                      {tr("Home depot (a train card's row)"), {}}});
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(tr("Cars' destinations (a train card's tab)"))) {
                ImGui::TextDisabled("\xE2\x80\x94");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(tr("Consist list (a train card's tab)"))) {
                rows("##sheet_cars", {{tr("Vehicles"), s.told ? count(f.cars) : std::string()},
                                      {tr("With traction (a train card's column)"), s.told ? count(f.engines) : std::string()},
                                      {tr("Axles (a train card's column)"), s.told ? count(f.axles) : std::string()},
                                      {tr("Mass, t (a train card's column)"), s.told ? count(f.mass_t) : std::string()},
                                      {tr("Length, m (a train card's column)"), s.told ? count(f.length_m) : std::string()},
                                      {tr("Tonnes per axle (a train card's column)"), per_axle},
                                      {tr("Car by car (a train card's row)"), {}}});
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(tr("Cargo (a train card's tab)"))) {
                ImGui::TextDisabled("\xE2\x80\x94");
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    if (!open) sheet_.clear();
}

// A station's plate clicked beside the graph: its name in full (a plate cuts a long one), where it
// is along the line, who sets its routes, the block sections to its neighbours.
void GraphDesk::show_station(const std::string& name) {
    const auto& in = client_.infra();
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        if (in.stations[i].name != name) continue;
        char km[32];
        std::snprintf(km, sizeof km, "%.1f", static_cast<double>(in.stations[i].at_mm) / 1e6);
        if (ui::ui_language() == ui::UiLanguage::russian)
            for (char& c : km)
                if (c == '.') c = ',';
        std::string text = name + "\n" + trf("km %s along the line", km);
        for (const auto& s : view_.stations)
            if (s.name == name && !s.control.empty()) text += "\n" + trf("Who sets its routes: %s", s.control.c_str());
        if (i > 0 && i - 1 < mini_.blocks.size()) text += "\n" + trf("Block sections to «%s»: %d", in.stations[i - 1].name.c_str(), mini_.blocks[i - 1]);
        if (i < mini_.blocks.size() && i + 1 < in.stations.size()) text += "\n" + trf("Block sections to «%s»: %d", in.stations[i + 1].name.c_str(), mini_.blocks[i]);
        note_title = tr("A station on the graph");
        note = std::move(text);
        ++note_serial;
        return;
    }
}

// Who wrote a mark, as the graph says it: «вы», «ДСП Берёзово (Иван)», «ДНЦ (Пётр)».
std::string GraphDesk::mark_card(const sg::GraphMark& mark) const {
    const auto& in = client_.infra();
    const double start = static_cast<double>(client_.hello().start_s) / 60.0;
    const auto clock = [&](const sg::Tick tick) { return graph_time_text(start + static_cast<double>(tick) / (60.0 * sg::ticks_per_second)); };
    const auto whole_minutes = [](const double seconds) { return static_cast<int>(std::max(1.0, std::floor(seconds / 60.0))); };
    switch (mark.kind) {
    case sg::GraphMark::Kind::held:
        if (mark.until == 0) return trf("Train %s stands before the closed entry signal %s since %s.", mark.number.c_str(), mark.text.c_str(), clock(mark.tick).c_str());
        if (mark.until - mark.tick < 60 * sg::ticks_per_second)
            return trf("Train %s stood before the closed entry signal %s from %s for %d s.", mark.number.c_str(), mark.text.c_str(), clock(mark.tick).c_str(),
                       static_cast<int>((mark.until - mark.tick) / sg::ticks_per_second));
        return trf("Train %s stood before the closed entry signal %s from %s to %s (%d min).", mark.number.c_str(), mark.text.c_str(), clock(mark.tick).c_str(),
                   clock(mark.until).c_str(), whole_minutes(static_cast<double>(mark.until - mark.tick) / sg::ticks_per_second));
    case sg::GraphMark::Kind::overtime:
        return trf("Train %s, stretch %s: %d min against the norm of %d min (+%d min).", mark.number.c_str(), mark.text.c_str(),
                   static_cast<int>(std::lround(mark.seconds / 60.0)), static_cast<int>(std::lround(mark.norm / 60.0)),
                   whole_minutes(static_cast<double>(mark.seconds) - static_cast<double>(mark.norm)));
    case sg::GraphMark::Kind::text: break;
    }
    std::string who;
    if (client_.mine(mark.from)) {
        who = tr("you");
    } else {
        if (mark.from.role == sg::Role::dnc) who = tr("DNC");
        else if (mark.from.role == sg::Role::dsp)
            who = !mark.from.districts.empty() && ix(mark.from.districts.front()) < in.stations.size()
                      ? trf("DSP of %s", in.at(mark.from.districts.front()).name.c_str())
                      : std::string(tr("DSP"));
        else who = tr("the server");
        if (!mark.author.empty()) who += " (" + mark.author + ")";
    }
    std::string text = mark.number.empty() ? mark.text : trf("Train %s: %s", mark.number.c_str(), mark.text.c_str());
    text += '\n';
    text += trf("Written by: %s, at %s.", who.c_str(), clock(mark.written).c_str());
    return text;
}

// A text mark is taken off by its author or by the ДНЦ; one written by itself, by the ДНЦ (the server checks the same).
bool GraphDesk::may_take(const sg::GraphMark& mark) const {
    const auto& you = client_.hello().you;
    if (you.role == sg::Role::dnc || you.role == sg::Role::admin) return true;
    return mark.kind == sg::GraphMark::Kind::text && client_.mine(mark.from);
}

void GraphDesk::put_mark(const GraphPick& pick, const std::string& words) {
    const auto& in = client_.infra();
    const double start = static_cast<double>(client_.hello().start_s) / 60.0;
    sg::GraphMark mark;
    mark.kind = sg::GraphMark::Kind::text;
    mark.tick = static_cast<sg::Tick>(std::max(0.0, std::round((pick.at.time - start) * 60.0 * sg::ticks_per_second)));
    if (!pick.at.station.empty()) {
        mark.station = in.station(pick.at.station);
        mark.track = pick.at.track;
    }
    if (mark.station == sg::StationId::none) mark.at_mm = static_cast<std::int64_t>(std::llround(pick.at.km * 1e6));
    mark.number = pick.number;
    if (!pick.number.empty() && client_.mirror.valid)
        for (const auto& train : client_.state().trains)
            if (train.number == pick.number) mark.train = train.id;
    mark.text = words;
    client_.session.mark(std::move(mark));
}

void GraphDesk::take_mark(const std::uint64_t id) {
    sg::GraphMark mark;
    mark.id = id;
    mark.removed = true;
    client_.session.mark(std::move(mark));
}

// The two small windows of the marks, over the graph: a new mark's words, and a mark's card.
void GraphDesk::mark_windows() {
    const float width = ImGui::GetFontSize() * 24.0f;
    if (asking_ && !ask_open_) {
        ask_open_ = true;
        words_.fill('\0');
        ImGui::OpenPopup("###graph_mark_new");
    }
    if (ImGui::BeginPopup("###graph_mark_new")) {
        ImGui::TextUnformatted(tr("A mark on the graph"));
        if (asking_) {
            std::string place = graph_place_text(view_, asking_->at);
            if (!asking_->number.empty()) place += " · " + trf("train %s", asking_->number.c_str());
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
            ImGui::TextUnformatted(place.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::SetNextItemWidth(width);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##words", tr("the mark's words"), words_.data(), words_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        const bool empty = words_[0] == '\0';
        bool close = false;
        ImGui::BeginDisabled(empty);
        if ((ImGui::Button(tr("Put the mark")) || enter) && !empty && asking_) {
            put_mark(*asking_, words_.data());
            close = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"))) close = true;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextDisabled("%s", tr("Every console of the line sees it, with who wrote it and when."));
        ImGui::PopTextWrapPos();
        if (close) {
            asking_.reset();
            ask_open_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (ask_open_) {
        asking_.reset(); // closed by a click beside it
        ask_open_ = false;
    }

    const auto found = std::find_if(client_.marks.begin(), client_.marks.end(), [&](const sg::GraphMark& m) { return m.id == card_; });
    if (card_ != 0 && found == client_.marks.end()) card_ = 0; // taken off meanwhile
    if (card_ != 0 && !card_open_) {
        card_open_ = true;
        ImGui::OpenPopup("###graph_mark_card");
    }
    if (ImGui::BeginPopup("###graph_mark_card")) {
        bool close = card_ == 0;
        if (card_ != 0) {
            const auto& mark = *found;
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
            ImGui::TextUnformatted(mark_card(mark).c_str());
            const bool may = may_take(mark);
            if (!may)
                ImGui::TextDisabled("%s", mark.kind == sg::GraphMark::Kind::text ? tr("Its author or the DNC takes it off.") : tr("Written by itself; the DNC takes it off."));
            ImGui::PopTextWrapPos();
            if (may) {
                if (ImGui::Button(tr("Take the mark off"))) {
                    take_mark(mark.id);
                    close = true;
                }
                ImGui::SameLine();
            }
            if (ImGui::Button(tr("Close"))) close = true;
        }
        if (close) {
            card_ = 0;
            card_open_ = false;
            if (view_.selected.starts_with("mark:")) view_.selected.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (card_open_) {
        card_ = 0;
        card_open_ = false;
    }
}

void GraphDesk::perform(const std::string& action) {
    const auto parts_of = [](const std::string& s) {
        std::vector<std::string> parts(1);
        for (const char c : s) {
            if (c == '|') parts.emplace_back();
            else parts.back() += c;
        }
        return parts;
    };
    const auto pick_of = [&](const std::vector<std::string>& parts) {
        GraphPick pick;
        pick.at.time = parts[0] == "now" && view_.now ? *view_.now : graph_time(parts[0]);
        if (parts.size() > 1) {
            char* end = nullptr;
            const double km = std::strtod(parts[1].c_str(), &end);
            if (end != parts[1].c_str() && *end == '\0') pick.at.km = km;
            else pick.at.station = parts[1];
        }
        if (parts.size() > 2) pick.number = parts[2];
        return pick;
    };
    const auto nth = [&](const std::string& n) -> const sg::GraphMark* {
        const auto index = static_cast<std::size_t>(std::max(1, std::atoi(n.c_str()))) - 1;
        return index < client_.marks.size() ? &client_.marks[index] : nullptr;
    };
    if (action == "graph.edit:on" || action == "graph.edit:off") {
        view_.edit = action == "graph.edit:on";
    } else if (action.starts_with("graph.mark.put:")) {
        const auto parts = parts_of(action.substr(15));
        if (parts.size() >= 4) put_mark(pick_of(parts), parts[3]);
    } else if (action.starts_with("graph.mark.ask:")) {
        asking_ = pick_of(parts_of(action.substr(15)));
        ask_open_ = false;
    } else if (action.starts_with("graph.mark.open:")) {
        if (const auto* mark = nth(action.substr(16))) {
            card_ = mark->id;
            card_open_ = false;
            view_.selected = "mark:" + std::to_string(mark->id);
            note_title = tr("A mark on the graph");
            note = mark_card(*mark);
            ++note_serial;
        }
    } else if (action.starts_with("graph.select:station:")) {
        // As a click on its plate beside the graph.
        mini_.selected_station = action.substr(21);
        show_station(mini_.selected_station);
    } else if (action.starts_with("graph.mark.take:")) {
        if (const auto* mark = nth(action.substr(16))) take_mark(mark->id);
    } else if (action.starts_with("graph.hover:")) {
        view_.hover = action.substr(12);
    } else if (action.starts_with("graph.select:train:")) {
        selected_train = action.substr(19);
        card_ = 0;
    } else if (action.starts_with("graph.card:")) {
        // A script's click on a thread: its card's window.
        selected_train = sheet_ = action.substr(11);
        card_ = 0;
    } else if (action.starts_with("graph.span:")) {
        span_ = std::clamp(std::atof(action.c_str() + 11), 10.0, 24.0 * 60.0);
    } else if (action.starts_with("graph.height:")) {
        view_.height_scale = std::max(1.0, std::atof(action.c_str() + 13)); // draw_graph keeps it to its levels
    } else if (action.starts_with("graph.scroll:")) {
        view_.scroll = std::clamp(std::atof(action.c_str() + 13), 0.0, 1.0);
    }
}

// ------------------------------------------------------------ the selector

SelectorDesk::SelectorDesk(Client& client) : client_(client) {}

std::string SelectorDesk::ringing() const {
    const auto& v = client_.voice;
    const auto& in = client_.infra();
    if (v.channel.incoming) return tr("Selector: the DNC is calling");
    for (const auto& n : v.neighbours)
        if (n.incoming && n.call == sg::CallState::ringing) return trf("Selector: %s is calling", in.at(n.station).name.c_str());
    return {};
}

void SelectorDesk::release() {
    if (talking_) client_.session.voice(sg::VoiceAction{sg::VoiceAction::Kind::talk, sg::StationId::none, false});
    if (line_talking_ != sg::StationId::none) client_.session.voice(sg::VoiceAction{sg::VoiceAction::Kind::talk, line_talking_, false});
    talking_ = false;
    line_talking_ = sg::StationId::none;
}

void SelectorDesk::draw(const Fonts& fonts, const double, bool* open) {
    const auto& v = client_.voice;
    const auto& in = client_.infra();
    const auto& hello = client_.hello();
    const bool dnc = hello.you.role == sg::Role::dnc;
    const std::string who = dnc ? std::string(tr("DNC")) : hello.station == sg::StationId::none ? std::string(tr("DSP")) : trf("DSP %s", in.at(hello.station).name.c_str());
    // The ДНЦ's table has a column more (who is in the channel): a wider window.
    ImGui::SetNextWindowSize({dnc ? 920.0f : 760.0f, 560.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(work_centre(), ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    ImGui::SetNextWindowBgAlpha(1.0f); // over the diagram: its lines must not show through the tables
    if (!ImGui::Begin((trf("Selector · %s", who.c_str()) + "###selector").c_str(), open)) {
        ImGui::End();
        return;
    }
    // The server carries the selector's voice between people's consoles; this console speaks with a microphone.
    const bool carried = hello.people && hello.voice;
    const bool can_speak = !carried || (sound && sound->speaks);
    const char* voice_title = tr("voice: on");
    if (!v.available || !client_.link) voice_title = tr("voice: none");
    else if (carried && !sound) voice_title = tr("voice: none at this console");
    else if (carried && sound->hears && !sound->speaks) voice_title = tr("voice: you hear, you cannot speak");
    else if (carried && !sound->hears && sound->speaks) voice_title = tr("voice: you speak, you do not hear");
    else if (carried && !sound->hears) voice_title = tr("voice: none at this console");
    else if (carried) voice_title = tr("voice: on");
    else if (hello.people) voice_title = tr("voice: none (calls only)");
    else if (hello.simulator) voice_title = tr("voice: none (the simulator)");
    title_right(voice_title);
    Context context;
    context.fonts = &fonts;
    const auto voice = [&](const sg::VoiceAction::Kind kind, const sg::StationId station = sg::StationId::none, const bool on = true) {
        client_.session.voice(sg::VoiceAction{kind, station, on});
    };
    if (!v.available || !client_.link) {
        ui::wrapped_hint(client_.link ? tr("The server does not relay voice: the selector does not work here.") : tr("No link to the server: the selector does not work."));
        ImGui::End();
        return;
    }
    if (carried && !sound) {
        std::vector<Block> banner(1);
        banner[0].kind = "banner";
        banner[0].tone = Tone::info;
        banner[0].lead = tr("No voice at this console:");
        banner[0].text = tr("the console in the game's window has no sound of its own. The calls ring and are answered, the button shows who speaks; the words are heard and said in the program openrts-arm.");
        draw_blocks(banner, context);
    } else if (carried && (!sound->note.empty() || !sound->hears)) {
        std::vector<Block> banner(1);
        banner[0].kind = "banner";
        banner[0].tone = Tone::warn;
        banner[0].lead = tr("Voice:");
        banner[0].text = !sound->note.empty() ? sound->note : std::string(tr("no sound device or the sound is off: you do not hear the selector"));
        draw_blocks(banner, context);
    } else if (carried) {
        // Nothing to warn of: the words go by the selector itself.
    } else if (hello.people) {
        std::vector<Block> banner(1);
        banner[0].kind = "banner";
        banner[0].tone = Tone::info;
        banner[0].lead = tr("No voice:");
        banner[0].text = tr("the voice is switched off on the server. A call rings at the other person's console, he answers or drops it, the button shows who speaks. The words themselves go by your usual voice chat. A bot answers by itself.");
        draw_blocks(banner, context);
    } else if (hello.simulator) {
        std::vector<Block> banner(1);
        banner[0].kind = "banner";
        banner[0].tone = Tone::info;
        banner[0].lead = tr("Simulator:");
        banner[0].text = tr("the other side is a bot. The calls ring and are answered, no voice is carried.");
        draw_blocks(banner, context);
    }
    const auto names = [&](const std::vector<sg::VoiceParty>& parties) {
        std::string text;
        for (const auto& p : parties) {
            if (!text.empty()) text += ", ";
            text += p.station == sg::StationId::none ? p.name : trf("%s (%s)", in.at(p.station).name.c_str(), p.name.c_str());
        }
        return text;
    };
    // A button that speaks while it is held.
    bool talking = false;
    const auto hold_button = [&](const char* label, const bool enabled, const float width) {
        ImGui::BeginDisabled(!enabled);
        const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
        ImGui::PushStyleColor(ImGuiCol_Button, diagram::mix(tone_colour(Tone::ok), window, 0.66f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, diagram::mix(tone_colour(Tone::ok), window, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, diagram::mix(tone_colour(Tone::ok), window, 0.2f));
        ImGui::Button(label, {width, 30.0f});
        const bool held = enabled && ImGui::IsItemActive();
        ImGui::PopStyleColor(3);
        ImGui::EndDisabled();
        return held;
    };

    // The ДНЦ's channel.
    ImGui::SeparatorText(dnc ? tr("The DNC's channel") : tr("The channel of the section's DNC"));
    if (dnc) {
        int holders = 0;
        for (const auto& n : v.neighbours) holders += n.who.user != 0 ? 1 : 0;
        chip({trf("in the channel: %d of %d DSP", static_cast<int>(v.channel.members.size()), holders), Tone::info, ""});
    } else {
        chip(v.channel.joined ? Chip{tr("you are in the channel"), Tone::ok, ""} : Chip{tr("you are not in the channel"), Tone::neutral, ""});
        if (v.channel.incoming) {
            ImGui::SameLine();
            chip({tr("the DNC is calling you"), Tone::warn, "bell"});
        }
    }
    if (!v.channel.speaking.empty()) {
        ImGui::SameLine();
        chip({trf("speaking: %s", names(v.channel.speaking).c_str()), Tone::info, ""});
    }
    {
        std::vector<Block> props(1);
        props[0].kind = "props";
        props[0].label_width = 130.0f;
        std::string members = names(v.channel.members);
        if (v.channel.dnc.user != 0 && !dnc) members = members.empty() ? v.channel.dnc.name : v.channel.dnc.name + ", " + members;
        props[0].properties.push_back({tr("In the channel"), members.empty() ? std::string(tr("nobody")) : members, Tone::normal});
        if (!dnc)
            props[0].properties.push_back({tr("The DNC"), v.channel.dnc.user != 0 ? v.channel.dnc.name : std::string(tr("no DNC on the line: the channel is silent")), Tone::normal});
        props[0].properties.push_back({tr("Heard"), tr("everything said in the channel: the DNC's words to all and the stations' answers"), Tone::normal});
        draw_blocks(props, context);
    }
    const char* speak_channel = can_speak ? tr("Speak into the channel: hold") : tr("Speak into the channel: no microphone");
    if (dnc) {
        talking = hold_button(speak_channel, can_speak, 300.0f);
        ImGui::SameLine();
        if (ImGui::Button(tr("Circular: call every DSP"), {290.0f, 30.0f})) voice(sg::VoiceAction::Kind::call_all);
    } else {
        // The ДНЦ's call first, on a row of its own: the answer stops the ringing.
        if (v.channel.incoming) {
            if (ImGui::Button(tr("Answer the DNC"), {200.0f, 30.0f})) voice(sg::VoiceAction::Kind::answer);
            ImGui::SameLine();
            if (ImGui::Button(tr("Drop (a call)"), {140.0f, 30.0f})) voice(sg::VoiceAction::Kind::decline);
        }
        talking = hold_button(speak_channel, v.channel.joined && can_speak, 300.0f);
        ImGui::SameLine();
        if (v.channel.joined) {
            if (ImGui::Button(tr("Leave the channel"), {200.0f, 30.0f})) voice(sg::VoiceAction::Kind::leave_channel);
        } else if (ImGui::Button(tr("Into the DNC's channel"), {200.0f, 30.0f})) {
            voice(sg::VoiceAction::Kind::join_channel);
        }
    }
    if (talking != talking_) {
        talking_ = talking;
        voice(sg::VoiceAction::Kind::talk, sg::StationId::none, talking);
    }
    if (carried && sound && sound->speaks) {
        // The microphone under the button: its level, so that a silent one is seen at once.
        if (speaking()) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(tr("The microphone is on:"));
            ImGui::SameLine();
            ImGui::ProgressBar(std::clamp(sound->level, 0.0f, 1.0f), {220.0f, 0.0f}, "");
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("the others are not heard while you hold the button"));
        } else {
            ui::wrapped_hint(tr("The microphone is on only while a talk button is held; the others are not heard meanwhile."));
        }
    }

    // The stations: a ДСП's neighbours, the ДНЦ's whole section.
    ImGui::Spacing();
    ImGui::SeparatorText(dnc ? tr("The section's stations") : tr("Neighbouring stations (by the stretches)"));
    if (ImGui::BeginTable("##lines", dnc ? 5 : 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn(tr("Station"), ImGuiTableColumnFlags_WidthFixed, 130.0f);
        // The names keep their width whatever the window's: in a narrow window it is the buttons' column
        // that gives way (the ДНЦ's five columns squeezed a stretched one into a letter's width).
        if (dnc) ImGui::TableSetupColumn(tr("Who holds it"), ImGuiTableColumnFlags_WidthFixed, 200.0f);
        else ImGui::TableSetupColumn(tr("Who is at the station"), ImGuiTableColumnFlags_WidthStretch);
        if (dnc) ImGui::TableSetupColumn(tr("Channel"), ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn(tr("Line (a call's state)"), ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableSetupColumn("##buttons", dnc ? ImGuiTableColumnFlags_WidthStretch : ImGuiTableColumnFlags_WidthFixed, 250.0f);
        ImGui::TableHeadersRow();
        for (const auto& n : v.neighbours) {
            ImGui::TableNextRow(ImGuiTableRowFlags_None, 32.0f);
            ImGui::PushID(static_cast<int>(ix(n.station)));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(in.at(n.station).name.c_str());
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            const auto& s = client_.state().stations[ix(n.station)];
            std::string holder_text = n.who.user != 0 ? n.who.name : std::string();
            if (holder_text.empty()) holder_text = client_.mirror.valid && s.control == sg::Control::dc ? (dnc ? tr("central control: you") : tr("central control: the DNC")) : tr("nobody: the automation");
            ui::wrapped_text(holder_text.c_str());
            if (dnc) {
                ImGui::TableNextColumn();
                const bool in_channel = std::any_of(v.channel.members.begin(), v.channel.members.end(), [&](const sg::VoiceParty& p) { return p.station == n.station; });
                if (n.who.user == 0) ImGui::TextDisabled("—");
                else chip(in_channel ? Chip{tr("in the channel"), Tone::ok, ""} : Chip{tr("not in the channel"), Tone::neutral, ""});
            }
            ImGui::TableNextColumn();
            const bool ringing_out = dnc ? std::find(v.channel.ringing.begin(), v.channel.ringing.end(), n.station) != v.channel.ringing.end()
                                         : n.call == sg::CallState::ringing && !n.incoming;
            const bool ringing_in = !dnc && n.call == sg::CallState::ringing && n.incoming;
            const bool talk = !dnc && n.call == sg::CallState::talking;
            if (ringing_out) chip({tr("a call: it rings"), Tone::info, ""});
            else if (ringing_in) chip({tr("is calling you"), Tone::warn, "bell"});
            else if (talk) chip({tr("a talk"), Tone::ok, ""});
            else ImGui::TextDisabled("—");
            ImGui::TableNextColumn();
            if (n.who.user == 0) {
                ImGui::TextDisabled("%s", tr("nobody to call"));
            } else if (ringing_out) {
                if (ImGui::Button(tr("Cancel the call"), {-FLT_MIN, 0.0f})) voice(sg::VoiceAction::Kind::cancel, n.station);
            } else if (ringing_in) {
                if (ImGui::Button(tr("Answer"), {110.0f, 0.0f})) voice(sg::VoiceAction::Kind::answer, n.station);
                ImGui::SameLine();
                if (ImGui::Button(tr("Drop (a call)"), {-FLT_MIN, 0.0f})) voice(sg::VoiceAction::Kind::decline, n.station);
            } else if (talk) {
                // One under the other: side by side their labels do not fit the column.
                ImGui::BeginDisabled(!can_speak);
                ImGui::Button(can_speak ? tr("Speak: hold") : tr("Speak: no microphone"), {-FLT_MIN, 0.0f});
                if (ImGui::IsItemActivated()) {
                    line_talking_ = n.station;
                    voice(sg::VoiceAction::Kind::talk, n.station, true);
                }
                if (ImGui::IsItemDeactivated() && line_talking_ == n.station) {
                    line_talking_ = sg::StationId::none;
                    voice(sg::VoiceAction::Kind::talk, n.station, false);
                }
                ImGui::EndDisabled();
                if (ImGui::Button(tr("Hang up"), {-FLT_MIN, 0.0f})) voice(sg::VoiceAction::Kind::hang_up, n.station);
            } else if (ImGui::Button(tr("Call"), {-FLT_MIN, 0.0f})) {
                voice(sg::VoiceAction::Kind::call, n.station);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ui::wrapped_hint(dnc ? tr("You always speak into your channel, with one button, while you hold it; every DSP in the channel hears you. «Вызвать» "
                              "rings at a station's DSP, «Циркуляр» at every DSP of the section; having answered, a DSP joins the channel himself, "
                              "with his «В канал ДНЦ». Nobody can be called at a station with no DSP.")
                         : tr("A call rings at the neighbour; you can speak only after he answers, and only with «Говорить» held. Only the two of "
                              "you hear a talk with a neighbour; the DNC speaks only into his channel, heard by every DSP in it."));

    // The selector's journal.
    ImGui::Spacing();
    ImGui::SeparatorText(tr("The selector's journal of the shift"));
    const float hint_h = ImGui::GetTextLineHeightWithSpacing() * 2.0f + 4.0f;
    if (ImGui::BeginTable("##notes", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                          {0.0f, std::max(90.0f, ImGui::GetContentRegionAvail().y - hint_h)})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Time"), ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableSetupColumn(tr("Who (the selector's journal)"), ImGuiTableColumnFlags_WidthFixed, 200.0f);
        ImGui::TableSetupColumn(tr("What (the selector's journal)"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Lasted"), ImGuiTableColumnFlags_WidthFixed, 72.0f);
        ImGui::TableHeadersRow();
        for (auto it = client_.voice_notes.rbegin(); it != client_.voice_notes.rend(); ++it) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(client_.time_text(it->tick).c_str());
            ImGui::TableNextColumn();
            ui::wrapped_text(it->who.c_str());
            ImGui::TableNextColumn();
            ui::wrapped_text(it->text.c_str());
            ImGui::TableNextColumn();
            if (it->lasted == 0) {
                ImGui::TextDisabled("—");
            } else {
                const auto seconds = (it->lasted + sg::ticks_per_second - 1) / sg::ticks_per_second;
                char text[32];
                std::snprintf(text, sizeof text, "%d:%02d", static_cast<int>(seconds / 60), static_cast<int>(seconds % 60));
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text).x));
                ImGui::TextUnformatted(text);
            }
        }
        ImGui::EndTable();
    }
    ui::wrapped_hint(tr("The words are not kept anywhere: the journal has who, to whom, when and for how long."));
    ImGui::End();
}

} // namespace openrts::dispatch
