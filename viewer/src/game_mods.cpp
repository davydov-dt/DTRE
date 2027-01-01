// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "game_mods.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/mods/bundle.hpp>
#include <openrts/mods/catalog.hpp>
#include <openrts/mods/host.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/trainplugin/script_plugin.hpp>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/mods/panel.hpp>
#include <openrts/ui/layout.hpp>
#endif

#include "game_mods_world.hpp"
#include "mod_ui.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {

namespace {

constexpr double seconds_per_day = 86400.0;

// The game's clock and pause as the server side's commands change them
// (single player: the game is the server, docs/mods-api.md §2.7).
class ClockWorld final : public mods::World {
public:
    GameMods::World* world = nullptr;

    mods::Outcome apply(const mods::Command& command) override {
        const auto& argument = command.arguments.front();
        if (command.kind == "time.set_time_of_day") {
            world->time_of_day = std::get<double>(argument);
        } else if (command.kind == "time.set_speed") {
            world->speed = static_cast<float>(std::get<double>(argument));
        } else if (command.kind == "time.set_paused") {
            world->paused = std::get<bool>(argument);
        } else if (world->data) {
            // Stage 2's: the scene's (game_mods_world.cpp).
            return world->data->apply(command);
        } else {
            return {.ok = false, .refusal = mods::Refusal::rule, .reason = trf("the game does not know the command %s", command.kind.c_str())};
        }
        return {};
    }
};

// Single player: the game's own server side's forms (ui.ShowTo) shown
// here, the player's clicks back to it (a network game's come from the
// server, form_open, and go back to it).
class LocalForms final : public mods::Forms {
public:
    ModUi* ui = nullptr;

    std::uint64_t open(const mods::FormSpec& spec, std::string& error) override {
        if (spec.player != 1) {
            error = tr("the player is not connected, or his openRTS shows no forms (older than protocol 2 revision 3)");
            return 0;
        }
        if (open_.size() >= 32) {
            error = trf("the player has %zu forms open (the most)", static_cast<std::size_t>(32));
            return 0;
        }
        const auto id = next_++;
        ui->form_open({.form = id,
                       .mod = spec.mod,
                       .source = spec.source,
                       .title = spec.title,
                       .document = spec.document,
                       .model = core::json5::write(spec.model),
                       .closable = spec.closable,
                       .width = spec.width,
                       .height = spec.height});
        open_.insert(id);
        return id;
    }
    void set_model(const std::uint64_t form, const core::json5::Value& members) override {
        if (open_.contains(form)) ui->form_model({.form = form, .model = core::json5::write(members)});
    }
    void close(const std::uint64_t form) override {
        if (open_.erase(form)) ui->form_close(form);
    }
    std::vector<mods::FormReply> take() override { return std::exchange(replies_, {}); }

    // What the player did in one (ModUi::take_form_messages).
    void received(const net::v2::MessageType type, const std::vector<std::uint8_t>& body) {
        if (type == net::v2::MessageType::form_event) {
            if (auto e = net::v2::decode_form_event(body); e && open_.contains(e->form) && replies_.size() < 1024)
                replies_.push_back({.form = e->form, .player = 1, .name = std::move(e->name), .value = std::move(e->value), .values = std::move(e->values)});
        } else if (type == net::v2::MessageType::form_closed) {
            if (const auto c = net::v2::decode_form_closed(body); c && open_.erase(c->form)) replies_.push_back({.form = c->form, .player = 1, .closed = true});
        }
    }

private:
    std::uint64_t next_ = 1;
    std::set<std::uint64_t> open_;
    std::vector<mods::FormReply> replies_;
};

// A mod id from a server's list: as a folder's name may be.
[[nodiscard]] bool good_mod_id(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    return std::all_of(id.begin(), id.end(), [](const char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.'; })
           && id != "." && id != "..";
}

} // namespace

struct GameMods::Impl {
    // First: the hosts below close their documents through it as they go.
    ModUi ui;
    LocalForms local_forms;
    std::unique_ptr<mods::ModHost> server; // single player: the game's own server's side
    std::unique_ptr<mods::ModHost> client;
    // A network game: the server's mods' client parts (§1.4), downloaded
    // into <user data>/server_mods/<hash>.zip and run with half the
    // limits (servers_mods_limits), made anew when the server's list changes.
    std::unique_ptr<mods::ModHost> servers;
    bool networked = false;
    std::filesystem::path user_data;
    // Native modules ("Native modules"): the installation whose MODS_OPENRTS
    // the player's own are in; the server's mods left out for bringing a
    // program (told in the window).
    std::filesystem::path root;
    std::vector<std::string> servers_refused;
    // The mods' shaders' guard (§1.17): the crash marker, the blocklist.
    std::unique_ptr<mods::ShaderGuard> shader_guard;
    std::set<std::uint64_t> shaders_noted; // told once: not loaded while the setting is off
    std::function<bool(std::uint32_t, const std::vector<std::uint8_t>&)> to_server;
    struct Download {
        net::v2::ModListEntry entry;
        std::filesystem::path file;
        std::string data;
        std::uint64_t next_offset = 0;
        int in_flight = 0;
        bool done = false;
        bool failed = false;
    };
    std::vector<Download> downloads; // the server's list, in its order
    bool list_changed = false;       // the servers' host made anew once every download is in
    // The player's word on them (the setting «Спрашивать перед скачиванием
    // модов сервера», off by default: given at once): asked while their list
    // waits for «Скачать» or «Отказаться»; refused, none of them runs.
    enum class Consent : std::uint8_t { given, asking, refused };
    Consent consent = Consent::given;
    std::map<std::string, std::shared_ptr<const core::Vfs>> servers_files; // their files by id (a form's links)
    // The server's world objects (stage 4) come before its mods' host is
    // made: kept for it (16 MB at most, the oldest left past it).
    std::deque<std::string> objects_waiting;
    std::size_t objects_waiting_bytes = 0;
    bool objects_waiting_told = false;
    std::size_t servers_count = 0;
    mods::Snapshot seen;   // the world the mods read
    // The last frame's end: the pause and pace the mods' commands left,
    // the time of day the clock shows now if nobody changed it.
    bool last_paused = false;
    float last_speed = 1.0f;
    double expected_time = 0.0;
    std::size_t count = 0;
    std::vector<mods::ModSource> pending; // found, loaded at the first frame
    bool server_loaded = false;           // the game's server side loaded before it (a train made while the scene loads)
    // The player's settings (<user data>/mod_settings/<id>.json5).
    std::filesystem::path settings_folder;
    // The watch: a mod whose files change reloaded at the next frame's start
    // (§9.3), looked at once a second of real time.
    bool watch = true;
    double since_watched = 0.0;
    std::vector<std::string> reload_asked; // the window's button: at the next frame's start
    GameModWorld* data = nullptr;          // the scene's world, given to both hosts once there
    double since_saved = 0.0;              // storage.Save written once a minute (single player)
#ifdef OPENRTS_HAS_IMGUI
    mods::PanelState panel;
#endif

    // The hosts there are, the server side first.
    [[nodiscard]] std::vector<mods::ModHost*> hosts() const {
        std::vector<mods::ModHost*> out;
        if (server) out.push_back(server.get());
        if (client) out.push_back(client.get());
        if (servers) out.push_back(servers.get());
        return out;
    }

    // --- a network game's server: its mods' messages, list and parts, its forms ---

    void network(std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> messages) {
        using net::v2::MessageType;
        for (const auto& [type, body] : messages) {
            switch (static_cast<MessageType>(type)) {
            case MessageType::form_open:
                if (const auto f = net::v2::decode_form_open(body)) ui.form_open(*f);
                break;
            case MessageType::form_model:
                if (const auto f = net::v2::decode_form_model(body)) ui.form_model(*f);
                break;
            case MessageType::form_close:
                if (const auto f = net::v2::decode_form_close(body)) ui.form_close(f->form);
                break;
            case MessageType::mod_list:
                if (const auto l = net::v2::decode_mod_list(body)) take_list(*l);
                break;
            case MessageType::mod_part:
                if (auto part = net::v2::decode_mod_part(body)) take_part(std::move(*part));
                break;
            case MessageType::mod_event:
            case MessageType::mod_event_latest:
                if (auto e = net::v2::decode_mod_event(body); e && servers)
                    servers->receive({.name = std::move(e->name), .body = std::move(e->body), .unreliable = type == static_cast<std::uint32_t>(MessageType::mod_event_latest)});
                break;
            case MessageType::world_objects: {
                std::string text(body.begin(), body.end());
                if (servers) {
                    servers->receive_objects(std::move(text));
                    break;
                }
                objects_waiting_bytes += text.size();
                objects_waiting.push_back(std::move(text));
                while (objects_waiting_bytes > (16u << 20) && objects_waiting.size() > 1) {
                    objects_waiting_bytes -= objects_waiting.front().size();
                    objects_waiting.pop_front();
                    if (!std::exchange(objects_waiting_told, true))
                        std::cout << tr("mods: the server's objects wait for its mods past 16 MB: the oldest left") << std::endl;
                }
                break;
            }
            default:
                break;
            }
        }
    }

    void take_list(const net::v2::ModList& list) {
        std::vector<Download> next;
        std::size_t wanted = 0;
        for (const auto& e : list.mods) {
            if (next.size() >= 64) break;
            if (!good_mod_id(e.id) || !mods::good_bundle_hash(e.hash) || e.size == 0 || e.size > mods::bundle_most_bytes) {
                std::cout << trf("mods: the server's mod %s is left out: its entry in the server's list is wrong", e.id.c_str()) << std::endl;
                continue;
            }
            Download d{.entry = e, .file = user_data / "server_mods" / (e.hash + ".zip")};
            // One kept from an earlier visit: the same bytes (its name is their hash).
            std::error_code ec;
            if (std::filesystem::is_regular_file(d.file, ec)) {
                std::ifstream in(d.file, std::ios::binary);
                const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (bytes.size() == e.size && mods::bundle_hash(bytes) == e.hash) d.done = true;
                else std::filesystem::remove(d.file, ec);
            }
            if (!d.done) ++wanted;
            next.push_back(std::move(d));
        }
        downloads = std::move(next);
        list_changed = true;
        // Something to download and the player wants to be asked first.
        consent = wanted > 0 && ask_before_download() ? Consent::asking : Consent::given;
        std::cout << trf("mods: the server offers %zu mods with parts for the players; %zu to download", downloads.size(), wanted) << std::endl;
        if (consent == Consent::asking) std::cout << tr("mods: waiting for the player's word on the server's mods") << std::endl;
    }

    void take_part(net::v2::ModPart part) {
        for (auto& d : downloads) {
            if (d.entry.id != part.id || d.entry.hash != part.hash || d.done || d.failed) continue;
            if (d.in_flight > 0) --d.in_flight;
            if (!part.error.empty()) {
                // "changed": the server's new list is coming.
                if (part.error != "changed") std::cout << trf("mods: the server did not give its mod %s: %s", d.entry.id.c_str(), part.error.c_str()) << std::endl;
                d.failed = true;
                return;
            }
            if (part.total != d.entry.size || part.offset != d.data.size() || (part.data.empty() && d.data.size() < d.entry.size)
                || d.data.size() + part.data.size() > d.entry.size) {
                std::cout << trf("mods: the server's mod %s came wrong; left out", d.entry.id.c_str()) << std::endl;
                d.failed = true;
                d.data.clear();
                return;
            }
            d.data += part.data;
            if (d.data.size() == d.entry.size) finish(d);
            return;
        }
    }

    void finish(Download& d) {
        std::error_code ec;
        if (mods::bundle_hash(d.data) != d.entry.hash) {
            std::cout << trf("mods: the server's mod %s came wrong; left out", d.entry.id.c_str()) << std::endl;
            d.failed = true;
        } else {
            std::filesystem::create_directories(d.file.parent_path(), ec);
            std::ofstream out(d.file, std::ios::binary | std::ios::trunc);
            out.write(d.data.data(), static_cast<std::streamsize>(d.data.size()));
            out.close();
            if (!out) {
                std::cout << trf("mods: the server's mod %s was not written to %s", d.entry.id.c_str(), core::path_text(d.file).c_str()) << std::endl;
                d.failed = true;
            } else {
                d.done = true;
                std::cout << trf("mods: downloaded the server's mod %s %s (%zu KB)", d.entry.id.c_str(), d.entry.version.c_str(),
                                 static_cast<std::size_t>(d.entry.size >> 10))
                          << std::endl;
            }
        }
        d.data.clear();
        d.data.shrink_to_fit();
    }

    // The parts asked: eight at most on their way (the server keeps 16 asks a player).
    void ask_parts() {
        if (!to_server || consent != Consent::given) return;
        int on_way = 0;
        for (const auto& d : downloads) on_way += d.in_flight;
        for (auto& d : downloads) {
            if (d.done || d.failed) continue;
            while (on_way < 8 && d.next_offset < d.entry.size) {
                const net::v2::ModAsk ask{.id = d.entry.id, .hash = d.entry.hash, .offset = d.next_offset};
                if (!to_server(static_cast<std::uint32_t>(net::v2::MessageType::mod_ask), net::v2::encode(ask))) return;
                d.next_offset += net::v2::mod_part_most;
                ++d.in_flight;
                ++on_way;
            }
        }
    }

    // Every download in (or failed): the servers' host made anew with them.
    void load_servers() {
        // The server's objects with no mods' list from it (it has none with
        // a part for the players, or its list is yet to come): a host with
        // no mods keeps them: their models are drawn, and what the server
        // set for the cars alone reaches this game's trains.
        if (!list_changed && consent != Consent::asking && !servers && !objects_waiting.empty()) {
            servers = std::make_unique<mods::ModHost>(mods::Side::client, mods::servers_mods_limits());
            if (data) servers->set_world_data(data);
            servers->set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
            servers->load({}, seen);
            for (auto& body : objects_waiting) servers->receive_objects(std::move(body));
            objects_waiting.clear();
            objects_waiting_bytes = 0;
        }
        if (!list_changed || consent == Consent::asking) return;
        if (consent == Consent::given) {
            for (const auto& d : downloads)
                if (!d.done && !d.failed) return;
        }
        list_changed = false;
        // The server's objects the old host has, for the new one (stage 4).
        std::string objects = servers ? servers->server_objects_state() : std::string();
        servers.reset();
        servers_files.clear();
        servers_count = 0;
        servers_refused.clear();
        const auto take_objects = [&] {
            if (!servers) return;
            if (!objects.empty()) servers->receive_objects(std::move(objects));
            for (auto& body : objects_waiting) servers->receive_objects(std::move(body));
            objects_waiting.clear();
            objects_waiting_bytes = 0;
        };
        // A host with none of the server's mods: its objects still stand in
        // the world, their models drawn; their components do nothing here.
        const auto bare = [&] {
            servers = std::make_unique<mods::ModHost>(mods::Side::client, mods::servers_mods_limits());
            if (data) servers->set_world_data(data);
            servers->set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
            servers->load({}, seen);
            take_objects();
        };
        if (consent == Consent::refused) {
            std::cout << tr("mods: the player refused the server's mods; the game goes on without them") << std::endl;
            bare();
            return;
        }
        std::vector<std::string> problems;
        mods::Catalog catalog;
        for (const auto& d : downloads) {
            if (!d.done) continue;
            if (auto source = mods::open_mod(d.file, d.entry.id, "server", problems)) {
                // A server never sends programs: a part with one is not run at all.
                if (const auto program = mods::executable_in(*source); !program.empty()) {
                    servers_refused.push_back(trf("The server's mod %s is left out: its part holds a program (%s). A server never sends programs.",
                                                  d.entry.id.c_str(), program.c_str()));
                    std::cout << "mods: " << servers_refused.back() << std::endl;
                    continue;
                }
                servers_files[d.entry.id] = source->files;
                catalog.mods.push_back(std::move(*source));
            }
        }
        catalog = mods::load_order(std::move(catalog));
        for (const auto& problem : problems) std::cerr << tr("error: ") << problem << std::endl;
        for (const auto& problem : catalog.problems) std::cerr << tr("error: ") << problem << std::endl;
        if (catalog.mods.empty()) {
            // None with a part for the players: the server's objects all the same.
            if (!objects.empty() || !objects_waiting.empty()) bare();
            return;
        }
        servers = std::make_unique<mods::ModHost>(mods::Side::client, mods::servers_mods_limits());
        servers->set_servers_mods(true);
        servers->set_native(native_policy(true));
        servers->set_view(&ui);
        servers->set_storage({.player_folder = user_data / "mods" / "servers"});
        servers->set_net([this](mods::NetMessage m) {
            if (!to_server) return;
            const auto type = m.unreliable ? net::v2::MessageType::mod_event_latest : net::v2::MessageType::mod_event;
            (void)to_server(static_cast<std::uint32_t>(type), net::v2::encode(net::v2::ModEvent{.name = std::move(m.name), .body = std::move(m.body)}));
        });
        if (data) servers->set_world_data(data);
        servers->set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
        servers_count = catalog.mods.size();
        servers->load(std::move(catalog.mods), seen);
        take_objects();
        std::cout << trf("mods: the server's mods run here: %zu", servers_count) << std::endl;
    }

    // What the player did in the forms: to the server, or to this game's own server side.
    void send_forms() {
        for (auto& [type, body] : ui.take_form_messages()) {
            if (networked) {
                if (to_server) (void)to_server(static_cast<std::uint32_t>(type), body);
            } else {
                local_forms.received(type, body);
            }
        }
    }
    // The scene's world (stage 2), the same for every host.
    void take_world(GameModWorld* world) {
        if (!world || data == world) return;
        data = world;
        for (auto* host : hosts()) host->set_world_data(world);
        if (server)
            server->set_storage({.server_files = core::find_user_data_directory() / "server" / "mods",
                                 .save_folder = core::find_user_data_directory() / "mods" / "save" / world->route().folder});
    }

    // Between frames: a mod reloaded on both sides as one (§9.3, the user
    // 2026-12-18): with those depending on it, every new version loaded or
    // none switched; each host writes the outcome in the journal.
    void reload(const std::string& id) { (void)mods::reload_together(hosts(), id); }

    // Native modules: the setting «Нативные модули модов» (off by default) and
    // the files the player confirmed, each by its SHA-256 (viewer_state.ini's
    // mods_native, mods_native_files). A server's mods' host looks for a
    // module only in the player's own MODS_OPENRTS.
    [[nodiscard]] static bool native_enabled() { return remembered("mods_native").value_or("0") == "1"; }
    [[nodiscard]] static std::vector<std::string> native_files() {
        std::vector<std::string> out;
        const std::string all = remembered("mods_native_files").value_or("");
        for (std::size_t from = 0; from < all.size();) {
            const auto to = std::min(all.find(',', from), all.size());
            if (to > from) out.push_back(all.substr(from, to - from));
            from = to + 1;
        }
        return out;
    }
    [[nodiscard]] mods::ModHost::NativePolicy native_policy(const bool of_server) const {
        mods::ModHost::NativePolicy policy{.enabled = native_enabled(), .allowed = native_files()};
        if (of_server) policy.installed = root / "MODS_OPENRTS";
        return policy;
    }
    // The rules to every host; the mods whose modules may load now reloaded.
    void apply_native() {
        for (auto* host : hosts()) {
            host->set_native(native_policy(host == servers.get()));
            for (const auto& m : host->native_modules()) {
                if (m.state == mods::ModHost::NativeState::allowed && std::find(reload_asked.begin(), reload_asked.end(), m.mod) == reload_asked.end())
                    reload_asked.push_back(m.mod);
            }
        }
    }

    // The setting (the panel's General): ask before downloading them.
    [[nodiscard]] static bool ask_before_download() { return remembered("ask_server_mods").value_or("0") == "1"; }

#ifdef OPENRTS_HAS_IMGUI
    // The question while it waits: the list with the sizes, «Скачать» or
    // «Отказаться».
    void draw_consent() {
        if (consent != Consent::asking) return;
        const auto view = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos({view->WorkPos.x + view->WorkSize.x * 0.5f, view->WorkPos.y + view->WorkSize.y * 0.4f}, ImGuiCond_Appearing, {0.5f, 0.5f});
        ImGui::SetNextWindowSizeConstraints({420.0f, 0.0f}, {620.0f, view->WorkSize.y * 0.8f});
        // In front of the windows the server opens meanwhile (its forms),
        // unless the player is typing into one.
        if (!ImGui::GetIO().WantTextInput) ImGui::SetNextWindowFocus();
        if (!ImGui::Begin(tr("The server's mods###server_mods_ask"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
            ImGui::End();
            return;
        }
        ui::wrapped_text(tr("The server runs script mods with parts for the players: windows, forms, sounds, keys. Download them and run them here?"));
        std::uint64_t to_download = 0;
        for (const auto& d : downloads) {
            const auto kb = static_cast<unsigned long long>((d.entry.size + 1023) >> 10);
            const std::string name = d.entry.name.empty() ? d.entry.id : d.entry.name;
            ui::wrapped_text(d.done ? trf("%s %s (%s): %llu KB, here already", name.c_str(), d.entry.version.c_str(), d.entry.id.c_str(), kb).c_str()
                                    : trf("%s %s (%s): %llu KB", name.c_str(), d.entry.version.c_str(), d.entry.id.c_str(), kb).c_str());
            if (!d.done) to_download += d.entry.size;
        }
        ui::wrapped_hint(trf("To download: %llu KB. Refused, the game goes on without these mods.", static_cast<unsigned long long>((to_download + 1023) >> 10)).c_str());
        if (ImGui::Button(tr("Download them"))) {
            consent = Consent::given;
            std::cout << tr("mods: the player agreed to download the server's mods") << std::endl;
        }
        ui::same_line_for(tr("Refuse them"));
        if (ImGui::Button(tr("Refuse them"))) consent = Consent::refused;
        ImGui::End();
    }
#endif
};

GameMods::GameMods() : impl_(std::make_unique<Impl>()) {}

GameMods::~GameMods() {
    // A lost GPU leaves the marker: the next start blocks the new shader.
    if (impl_ && impl_->shader_guard) impl_->shader_guard->ended(renderer::device_lost());
}

std::size_t GameMods::count() const noexcept {
    return impl_->count + impl_->servers_count;
}

ModUi& GameMods::ui() {
    return impl_->ui;
}

std::vector<mods::DrawnObject> GameMods::drawn_objects() const {
    std::vector<mods::DrawnObject> out;
    for (const auto* host : {impl_->client.get(), impl_->servers.get()}) {
        if (!host) continue;
        auto some = host->drawn_objects();
        for (auto& o : some) o.of_server = host == impl_->servers.get();
        out.insert(out.end(), std::make_move_iterator(some.begin()), std::make_move_iterator(some.end()));
    }
    return out;
}

void GameMods::animations_said(std::vector<mods::AnimationNews> news) {
    if (news.empty()) return;
    const auto servers = std::stable_partition(news.begin(), news.end(), [](const auto& n) { return !n.of_server; });
    std::vector<mods::AnimationNews> theirs(std::make_move_iterator(servers), std::make_move_iterator(news.end()));
    news.erase(servers, news.end());
    if (impl_->client && !news.empty()) impl_->client->animations_said(std::move(news));
    if (impl_->servers && !theirs.empty()) impl_->servers->animations_said(std::move(theirs));
}

std::vector<mods::DrawnLight> GameMods::drawn_lights() const {
    std::vector<mods::DrawnLight> out;
    for (const auto* host : {impl_->client.get(), impl_->servers.get()}) {
        if (!host) continue;
        auto some = host->drawn_lights();
        out.insert(out.end(), some.begin(), some.end());
    }
    return out;
}

mods::DrawnPost GameMods::drawn_post() const {
    if (!impl_->client || !post_effects_allowed()) return {};
    return impl_->client->drawn_post();
}

namespace {
int post_effects_setting = -1; // remembered("mods_post_effects") read once
}

bool GameMods::post_effects_allowed() {
    if (post_effects_setting < 0) post_effects_setting = remembered("mods_post_effects").value_or("1") == "1" ? 1 : 0;
    return post_effects_setting == 1;
}

void GameMods::allow_post_effects(const bool on) {
    post_effects_setting = on ? 1 : 0;
    remember("mods_post_effects", on ? "1" : "0");
}

namespace {
int shaders_setting = -1, server_shaders_setting = -1; // remembered once
}

bool GameMods::shaders_allowed() {
    if (shaders_setting < 0) shaders_setting = remembered("mods_shaders").value_or("0") == "1" ? 1 : 0;
    return shaders_setting == 1;
}

void GameMods::allow_shaders(const bool on) {
    shaders_setting = on ? 1 : 0;
    remember("mods_shaders", on ? "1" : "0");
}

bool GameMods::server_shaders_allowed() {
    if (server_shaders_setting < 0) server_shaders_setting = remembered("mods_server_shaders").value_or("0") == "1" ? 1 : 0;
    return server_shaders_setting == 1;
}

void GameMods::allow_server_shaders(const bool on) {
    server_shaders_setting = on ? 1 : 0;
    remember("mods_server_shaders", on ? "1" : "0");
}

mods::ShaderGuard* GameMods::shader_guard() noexcept {
    return impl_->shader_guard.get();
}

std::vector<GameMods::ShaderPass> GameMods::shader_passes() {
    auto& i = *impl_;
    std::vector<ShaderPass> out;
    if (!i.shader_guard) return out;
    const auto take = [&](mods::ModHost* host, const bool servers) {
        if (!host) return;
        for (auto& s : host->drawn_post_shaders()) {
            if (!(servers ? server_shaders_allowed() : shaders_allowed())) {
                if (i.shaders_noted.insert(s.hash).second)
                    std::cout << (servers ? trf("mods: the shader %s of the server's mod %s is not loaded: the setting «Шейдеры из модов сервера» is off",
                                                s.path.c_str(), s.mod.c_str())
                                          : trf("mods: the shader %s of %s is not drawn: the setting «Шейдеры модов» is off", s.path.c_str(),
                                                s.mod.c_str()))
                              << std::endl;
                continue;
            }
            if (i.shader_guard->blocked(s.hash)) {
                host->shader_failed(s.id, trf("blocked: the game crashed or lost the GPU while it was new (its line in %s)",
                                              i.shader_guard->blocklist_file().string().c_str()));
                continue;
            }
            if (servers && !i.shader_guard->pin(s.mod, s.path, s.hash)) {
                host->shader_failed(s.id, tr("refused: its text changed during the session (a server's shader keeps its first hash)"));
                continue;
            }
            out.push_back({std::move(s), servers});
        }
    };
    take(i.client.get(), false);
    take(i.servers.get(), true);
    return out;
}

void GameMods::shader_failed(const std::uint64_t id, const bool servers, const std::string& why) {
    auto& i = *impl_;
    if (auto* host = servers ? i.servers.get() : i.client.get()) host->shader_failed(id, why);
}

std::vector<mods::DrawnCar> GameMods::drawn_cars() const {
    std::vector<mods::DrawnCar> out;
    for (const auto* host : {impl_->client.get(), impl_->servers.get()}) {
        if (!host) continue;
        auto some = host->drawn_cars();
        out.insert(out.end(), std::make_move_iterator(some.begin()), std::make_move_iterator(some.end()));
    }
    return out;
}

std::string GameMods::command(const std::string_view request, const bool may_change) {
    const auto parsed = core::json5::parse(request);
    const auto* side = parsed.ok() ? parsed.value->find("side") : nullptr;
    const bool servers = side && side->is_string() && side->string == "server";
    // The server's side: single player's own, else the server's mods at this player.
    auto* host = servers ? (impl_->server ? impl_->server.get() : impl_->servers.get()) : impl_->client.get();
    if (!host) return "{ok: false, error: " + core::json5::quote(servers ? tr("no server's mods here") : tr("no mods of the player's here")) + "}";
    return host->command(request, may_change);
}

void GameMods::draw_ui() {
    impl_->ui.draw();
#ifdef OPENRTS_HAS_IMGUI
    impl_->draw_consent();
#endif
}

void GameMods::start(const std::filesystem::path& root, const bool networked) {
    started_ = true;
    auto& i = *impl_;
    i.networked = networked;
    i.root = root;
    i.user_data = core::find_user_data_directory();
    // The mods' shaders' guard: a marker the last run left blocks its shader now.
    i.shader_guard = std::make_unique<mods::ShaderGuard>(i.user_data / "mods");
    for (const auto& mod : i.shader_guard->take_crashed()) {
        const auto text = trf("The shader of the mod %s is switched off: last time the game crashed or lost the video card while it was new. "
                              "Taking its line out of %s turns it back on.",
                              mod.c_str(), i.shader_guard->blocklist_file().string().c_str());
        std::cout << text << std::endl;
        i.ui.message(text, "box");
    }
    i.local_forms.ui = &i.ui;
    i.ui.set_form_files([&i](const std::string& id) -> std::shared_ptr<const core::Vfs> {
        const auto it = i.servers_files.find(id);
        return it == i.servers_files.end() ? nullptr : it->second;
    });
    auto catalog = mods::load_order(mods::player_mods(root, core::load_installation_config(root)));
    for (const auto& problem : catalog.problems) std::cerr << tr("error: ") << problem << std::endl;
    if (catalog.mods.empty()) return;
    // The player's values over mod.json5's defaults.
    i.settings_folder = core::find_user_data_directory() / "mod_settings";
    // The watch on unless the player turned it off (viewer_state.ini's
    // mods_watch; the user 2026-12-18: on by default, as in Garry's Mod).
    if (const auto kept = remembered("mods_watch")) i.watch = *kept != "0";
    std::vector<std::string> problems;
    for (auto& mod : catalog.mods) mods::apply_saved_settings(mod.manifest, i.settings_folder, problems);
    for (const auto& problem : problems) std::cerr << tr("warning: ") << problem << std::endl;
    i.count = catalog.mods.size();
    // Their lines into the game's log (std::cout: the console, openrts.log).
    if (!networked) i.server = std::make_unique<mods::ModHost>(mods::Side::server);
    i.client = std::make_unique<mods::ModHost>(mods::Side::client);
    // A car's data as described (docs/mods-api.md §6.5): car:GetData and SetData go by it.
    for (auto* host : {i.server.get(), i.client.get()}) {
        if (host) host->set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
        if (host) host->set_native(i.native_policy(false));
    }
    // Stage 3: the player's windows, sounds, keys; single player's forms here.
    i.client->set_view(&i.ui);
    if (i.server) i.server->set_forms(&i.local_forms);
    // storage (§6.9): the player's own in <user data>/mods; single player's
    // server side keeps its files where a server on this computer does and
    // its storage.Save by route (written once a minute and at the end).
    const auto data = core::find_user_data_directory();
    i.client->set_storage({.player_folder = data / "mods"});
    // net (§6.8): in single player the two sides in one process, the
    // player's id 1; a network game's has no way to the server yet.
    if (i.server) {
        i.server->set_net([&i](mods::NetMessage m) {
            if (i.client) i.client->receive(std::move(m));
        });
        // The world's objects (stage 4): packed and unpacked as over the network.
        i.server->set_objects_out([&i](std::uint64_t, std::string body) {
            if (i.client) i.client->receive_objects(std::move(body));
        });
        i.client->set_net([&i](mods::NetMessage m) {
            m.player = 1;
            if (i.server) i.server->receive(std::move(m));
        });
    }
    i.pending = std::move(catalog.mods);
}

void GameMods::train_spawning(const std::filesystem::path& root, GameModWorld* data, const bool networked, const double time_of_day,
                              mods::TrainDraft& draft) {
    // A network game's trains are the server's: its mods were asked there.
    if (networked) return;
    if (!started_) start(root, networked);
    auto& i = *impl_;
    if (!i.server) return;
    i.take_world(data);
    if (!i.server_loaded && !i.pending.empty()) {
        // The mods run before the trains are made, as on a server: their
        // main files read the clock the game starts with; the world stands.
        i.server_loaded = true;
        i.seen = {.tick = 0, .now = 0.0, .time_of_day = time_of_day, .paused = true, .speed = 1.0};
        i.server->load(i.pending, i.seen);
    }
    i.server->train_spawning(draft);
}

void GameMods::frame(World world, const double elapsed) {
    auto& i = *impl_;
    // A network game's server: its forms, its mods' list, parts and messages.
    if (world.to_server) i.to_server = std::move(world.to_server);
    i.network(std::move(world.from_server));
    i.ask_parts();
    if (world.data && !i.data && i.servers) i.servers->set_world_data(world.data);
    i.load_servers();
    // What the server set for the cars alone (§6.5): on this game's trains too.
    if (world.data) world.data->server_car_data(i.servers ? i.servers->car_data_sets() : std::vector<mods::ModHost::CarDataSetInfo>{});
    if (!i.server && !i.client && !i.servers) {
        i.send_forms();
        return;
    }
    // The boundary between frames: the reloads asked for, then those of the watch.
    for (const auto& id : std::exchange(i.reload_asked, {})) i.reload(id);
    i.since_watched += elapsed;
    if (i.watch && i.pending.empty() && i.since_watched >= 1.0) {
        i.since_watched = 0.0;
        std::vector<std::string> changed;
        for (auto* host : i.hosts()) {
            for (auto& id : host->changed_on_disk()) {
                if (std::find(changed.begin(), changed.end(), id) == changed.end()) changed.push_back(std::move(id));
            }
        }
        for (const auto& id : changed) i.reload(id);
    }
    // The scene's world (stage 2), the same for both sides.
    if (world.data) {
        world.data->set_clock(world.season, world.weather);
        i.take_world(world.data);
    }
    if (!i.pending.empty()) {
        // Loaded at the first frame: their main files read the clock as it is.
        i.seen = {.tick = 0, .now = 0.0, .time_of_day = world.time_of_day, .paused = world.paused || world.standing,
                  .speed = static_cast<double>(world.speed)};
        // The server side unless a train made while the scene loaded had it loaded (train_spawning).
        if (i.server && !std::exchange(i.server_loaded, true)) i.server->load(i.pending, i.seen);
        if (i.client) i.client->load(std::exchange(i.pending, {}), i.seen);
        i.last_paused = world.paused;
        i.last_speed = world.speed;
        i.expected_time = world.time_of_day;
    }
    if (i.server && i.seen.tick > 0) {
        // What the player changed since the last frame (the keys, the panel,
        // a loaded game): his change wins over a mod's command this tick (§2.5).
        const char* who = tr("the player");
        if (world.paused != i.last_paused) i.server->changed_by("time.paused", who, world.paused);
        if (world.speed != i.last_speed) i.server->changed_by("time.speed", who, static_cast<double>(world.speed));
        if (std::abs(world.time_of_day - i.expected_time) > 0.01) i.server->changed_by("time.time_of_day", who, world.time_of_day);
    }
    const bool stands = world.paused || world.standing;
    const double dt = stands ? 0.0 : elapsed * static_cast<double>(world.speed);
    i.seen.tick += 1;
    i.seen.time_of_day = world.time_of_day;
    i.seen.paused = stands;
    i.seen.speed = static_cast<double>(world.speed);
    if (i.server) {
        ClockWorld applier;
        applier.world = &world;
        i.server->slot(i.seen, dt);
        i.server->apply(1, applier);
        i.server->apply(3, applier);
        i.server->apply(4, applier);
        i.server->end_tick(elapsed);
        i.since_saved += elapsed;
        if (i.since_saved >= 60.0) {
            i.since_saved = 0.0;
            i.server->save_storage();
        }
    }
    if (i.client) i.client->frame(i.seen, elapsed);
    if (i.servers) i.servers->frame(i.seen, elapsed);
    i.send_forms();
    i.seen.now += dt;
    // What the commands left, and where the clock goes by the frame
    // (ClockControls::advance, after this): the next frame's "before".
    i.last_paused = world.paused;
    i.last_speed = world.speed;
    const double moved = world.paused || world.standing ? 0.0 : elapsed * static_cast<double>(world.speed);
    i.expected_time = std::fmod(world.time_of_day + moved, seconds_per_day);
    if (i.expected_time < 0.0) i.expected_time += seconds_per_day;
}

#ifdef OPENRTS_HAS_IMGUI

namespace {

// The Luau train plugins (docs/mods-api.md §7): not mods, scripts all the
// same, with their limits and Debug values.
void draw_train_plugins() {
    const auto plugins = trainplugin::script_plugins();
    if (plugins.empty()) return;
    ImGui::SeparatorText(tr("Train plugins (Luau)"));
    for (std::size_t k = 0; k < plugins.size(); ++k) {
        const auto& p = plugins[k];
        ImGui::PushID(static_cast<int>(k));
        const auto slash = p.file.find_last_of('/');
        const std::string name = slash == std::string::npos ? p.file : p.file.substr(slash + 1);
        const auto header = name + " (" + p.engine + ")";
        if (ImGui::CollapsingHeader((header + "###plugin").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            ui::wrapped_text(p.file.c_str());
            if (p.failed) ui::wrapped_text(tr("Stopped: the car's default module (the keyboard) drives it."));
            else if (p.skipping) ui::wrapped_text(tr("Over its operations: its steps are skipped until its average comes down."));
            else ui::wrapped_text(tr("Running."));
            ui::wrapped_text(trf("A step: %.0f operations on average (at most %.0f), %.3f ms of the processor (a warning over %.2f ms); its memory: %zu of %zu KB.",
                                 p.step_ops, p.step_ops_limit, p.step_ms, p.step_limit_ms, p.memory >> 10, p.memory_limit >> 10)
                                 .c_str());
            ui::wrapped_text(trf("Steps: %llu, skipped: %llu; read anew: %llu times.", static_cast<unsigned long long>(p.steps),
                                 static_cast<unsigned long long>(p.skipped), static_cast<unsigned long long>(p.reloads))
                                 .c_str());
            if (!p.error.empty()) {
                if (p.failed) ui::wrapped_text(trf("Why: %s", p.error.c_str()).c_str());
                else ui::wrapped_text(trf("Its new file was not taken: %s", p.error.c_str()).c_str());
            }
            for (const auto& [value_name, value] : p.values) ui::wrapped_text((value_name + ": " + value).c_str());
            if (!p.lines.empty()) {
                ui::wrapped_hint(tr("Its last lines (print):"));
                const std::size_t from = p.lines.size() > 16 ? p.lines.size() - 16 : 0;
                for (std::size_t n = from; n < p.lines.size(); ++n) ui::wrapped_text(p.lines[n].c_str());
            }
        }
        ImGui::PopID();
    }
}

} // namespace

void GameMods::draw(bool& open) {
    ImGui::SetNextWindowSize({520.0f, 420.0f}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(tr("Scripts (mods)###scripts"), &open)) {
        ImGui::End();
        return;
    }
    auto& i = *impl_;
    // The server's mods coming (a network game).
    if (i.consent == Impl::Consent::asking) ui::wrapped_hint(tr("The server's mods: waiting for your \"Download them\" or \"Refuse them\"."));
    if (i.consent == Impl::Consent::refused && !i.downloads.empty()) ui::wrapped_hint(tr("The server's mods: refused; the game goes on without them."));
    for (const auto& d : i.downloads) {
        if (d.done || i.consent != Impl::Consent::given) continue;
        if (d.failed) ui::wrapped_hint(trf("The server's mod %s: not downloaded (the game's log says why).", d.entry.id.c_str()).c_str());
        else ui::wrapped_hint(trf("The server's mod %s: downloading, %zu of %zu KB.", d.entry.id.c_str(), d.data.size() >> 10, static_cast<std::size_t>(d.entry.size >> 10)).c_str());
    }
    for (const auto& refused : i.servers_refused) ui::wrapped_hint(refused.c_str());
    if (!i.server && !i.client && !i.servers) {
        ui::wrapped_hint(tr("No script mods: put a mod with a mod.json5 in MODS_OPENRTS and switch it on in the start menu (docs/mods-api.md)."));
        draw_train_plugins();
        i.ui.draw_keys();
        ImGui::End();
        return;
    }
    if (ui::wrapped_checkbox(tr("Reload a mod when its files change (looked at once a second)"), &i.watch)) remember("mods_watch", i.watch ? "1" : "0");
    // Pause and resume on the side shown; a reload and a setting on both
    // sides (single player: the same mod on each), the setting kept.
    const auto actions_for = [&i](mods::ModHost& host) {
        mods::PanelActions actions;
        actions.pause = [&host](const std::string& id) { (void)host.pause(id); };
        actions.resume = [&host](const std::string& id) { (void)host.resume(id); };
        actions.reload = [&i](const std::string& id) { i.reload_asked.push_back(id); };
        actions.set_breakpoint = [&host](const std::string& id, const std::string& file, const int line) {
            std::string error;
            return host.set_breakpoint(id, file, line, error) ? std::string() : error;
        };
        actions.clear_breakpoint = [&host](const std::string& id, const std::string& file, const int line) { (void)host.clear_breakpoint(id, file, line); };
        actions.set_setting = [&i](const std::string& id, const std::string& name, const core::json5::Value& value) {
            bool set = false;
            for (auto* side : i.hosts()) set = side->set_setting(id, name, value) || set;
            if (!set) return false;
            for (const auto& s : i.hosts().back()->status()) {
                if (s.id != id) continue;
                std::string error;
                if (!mods::save_settings(s.id, s.settings, i.settings_folder, error)) std::cerr << tr("error: ") << error << std::endl;
            }
            return true;
        };
        return actions;
    };
    // The settings once: with the first side shown.
    const char* settings_by = tr("Its settings, yours (kept in your openRTS folder; the rest are mod.json5's):");
    if (i.server) {
        ImGui::PushID("server");
        ImGui::SeparatorText(tr("The game's server side (single player)"));
        mods::draw_mods_panel(i.server->status(), {.frames = true, .settings_by = settings_by, .settings = true}, actions_for(*i.server), i.panel);
        ImGui::PopID();
    }
    if (i.client) {
        ImGui::PushID("client");
        ImGui::SeparatorText(tr("The player's side"));
        mods::draw_mods_panel(i.client->status(), {.frames = true, .settings_by = settings_by, .settings = !i.server}, actions_for(*i.client), i.panel);
        ImGui::PopID();
    }
    if (i.servers && (i.servers_count > 0 || i.consent == Impl::Consent::refused)) {
        ImGui::PushID("servers");
        ImGui::SeparatorText(tr("The server's mods (their parts for the players, downloaded)"));
        mods::draw_mods_panel(i.servers->status(), {.frames = true, .settings = false}, actions_for(*i.servers), i.panel);
        ImGui::PopID();
    }
    // Their native modules: the setting, each file with its hash, its confirmation.
    std::vector<mods::ModHost::NativeModule> native;
    for (const auto* host : i.hosts()) {
        auto some = host->native_modules();
        native.insert(native.end(), std::make_move_iterator(some.begin()), std::make_move_iterator(some.end()));
    }
    if (!native.empty() || Impl::native_enabled()) {
        mods::NativePanelActions native_actions;
        native_actions.enable = [&i](const bool on) {
            remember("mods_native", on ? "1" : "0");
            std::cout << (on ? tr("mods: the player turned the mods' native modules on") : tr("mods: the player turned the mods' native modules off")) << std::endl;
            i.apply_native();
        };
        native_actions.confirm = [&i](const mods::ModHost::NativeModule& m) {
            auto files = Impl::native_files();
            if (std::find(files.begin(), files.end(), m.hash) == files.end()) files.push_back(m.hash);
            std::string all;
            for (const auto& hash : files) all += (all.empty() ? "" : ",") + hash;
            remember("mods_native_files", all);
            std::cout << trf("mods: the player confirmed the native module %s of %s (SHA-256 %s)", m.name.c_str(), m.mod.c_str(), m.hash.c_str()) << std::endl;
            i.apply_native();
        };
        mods::draw_native_panel(native, Impl::native_enabled(), native_actions, i.panel);
    }
    draw_train_plugins();
    i.ui.draw_keys();
    ImGui::End();
}

void GameMods::open_settings_windows() {
    impl_->panel.open_all_settings = true;
}

#else

void GameMods::draw(bool&) {}
void GameMods::open_settings_windows() {}

#endif

} // namespace openrts::viewer
