// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Stage 2 (docs/mods-api.md §6.8, §6.9): `net`'s events between a mod's two
// sides and `storage`. The events are packed (§4.6's values and handles),
// held to their MaxSize and MaxRate when they reach the server, and leave
// the server in the outputs phase within each player's 64 KB a second
// (§1.6); single player hands them from one host to the other, a network
// game has no message for them yet (they are dropped and told once).
// storage.Server's files are written by a thread of their own, so a mod
// writing a lot holds neither the tick nor the frame up.

#include "host_internal.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;
namespace fs = std::filesystem;

namespace {

constexpr std::size_t net_default_size = 16u << 10;
constexpr std::size_t net_most_size = 64u << 10;
constexpr double net_default_rate = 20.0;
constexpr double net_player_bytes = 64.0 * 1024.0; // a mod's (all mods') sending to one player a second
constexpr std::size_t net_most_events = 256;       // a mod's declared events
constexpr std::size_t net_incoming_most = 4096;    // waiting to be handled
constexpr std::size_t server_file_most = 16u << 20;
constexpr std::uint64_t server_mod_most = 256ull << 20;
constexpr std::size_t server_pending_most = 64u << 20;
constexpr std::size_t save_most = 4u << 20;
constexpr std::size_t player_most = 1u << 20;

// The files written off the tick.
class Writer {
public:
    enum class Kind : std::uint8_t { write, append, remove };
    struct Op {
        fs::path path;
        Kind kind = Kind::write;
        std::string text;
    };

    ~Writer() {
        {
            std::lock_guard lock(mutex_);
            quit_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    void push(Op op) {
        {
            std::lock_guard lock(mutex_);
            pending_bytes_ += op.text.size();
            ++pending_[op.path.generic_string()];
            queue_.push_back(std::move(op));
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
        }
        wake_.notify_all();
    }

    // Until what is queued for `path` (empty: everything) is written.
    void flush(const fs::path& path = {}) {
        std::unique_lock lock(mutex_);
        const auto key = path.generic_string();
        idle_.wait(lock, [&] { return key.empty() ? queue_.empty() && !busy_ : !pending_.contains(key); });
    }

    [[nodiscard]] std::size_t pending_bytes() {
        std::lock_guard lock(mutex_);
        return pending_bytes_;
    }

    [[nodiscard]] std::vector<std::string> take_errors() {
        std::lock_guard lock(mutex_);
        return std::exchange(errors_, {});
    }

private:
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return quit_ || !queue_.empty(); });
            if (queue_.empty()) {
                if (quit_) return;
                continue;
            }
            auto op = std::move(queue_.front());
            queue_.pop_front();
            busy_ = true;
            lock.unlock();
            std::string error;
            std::error_code ec;
            if (op.kind == Kind::remove) {
                fs::remove(op.path, ec);
            } else {
                fs::create_directories(op.path.parent_path(), ec);
                std::ofstream out(op.path, op.kind == Kind::append ? std::ios::binary | std::ios::app : std::ios::binary | std::ios::trunc);
                out.write(op.text.data(), static_cast<std::streamsize>(op.text.size()));
                if (!out) error = op.path.generic_string();
            }
            lock.lock();
            busy_ = false;
            pending_bytes_ -= std::min(pending_bytes_, op.text.size());
            const auto key = op.path.generic_string();
            if (auto it = pending_.find(key); it != pending_.end() && --it->second == 0) pending_.erase(it);
            if (!error.empty()) errors_.push_back(std::move(error));
            idle_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<Op> queue_;
    std::map<std::string, std::size_t> pending_;
    std::size_t pending_bytes_ = 0;
    std::vector<std::string> errors_;
    bool quit_ = false, busy_ = false;
    std::thread thread_;
};

} // namespace

struct NetState {
    struct Declared {
        std::string name; // "<mod>/<name>"
        std::size_t mod{}; // the version's key that declared it
        bool unreliable = false;
        std::size_t max_size = net_default_size;
        double max_rate = net_default_rate;
        std::uint64_t on_server{}, on_client{};
    };
    std::map<std::string, Declared> declared;
    std::function<void(NetMessage)> send;
    bool told_no_transport = false;
    std::deque<NetMessage> incoming;
    std::size_t incoming_dropped = 0;
    // The server: each player's MaxRate bucket per event, the journal's count of dropped ones.
    struct Bucket {
        double tokens = 0.0;
        Clock::time_point filled{};
        bool started = false;
        std::size_t dropped = 0;
        Clock::time_point told{};
    };
    std::map<std::pair<std::uint64_t, std::string>, Bucket> rate;
    // The server's outgoing events per player (0: everyone), with each one's budget.
    struct Outgoing {
        std::deque<NetMessage> queue;
        double budget = net_player_bytes;
    };
    std::map<std::uint64_t, Outgoing> outgoing;
    // Storage.
    StorageOptions storage;
    struct Values {
        bool read = false;
        std::map<std::string, std::pair<core::json5::Value, std::size_t>> values; // key → value, its bytes
        std::size_t bytes = 0;
        bool dirty = false;
    };
    std::map<std::string, Values> save, player; // by mod id
    Clock::time_point player_written{};
    struct Files {
        bool scanned = false;
        std::map<std::string, std::uint64_t> sizes;
        std::uint64_t used = 0;
    };
    std::map<std::string, Files> files; // by mod id
    Writer writer;
};

namespace {

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

NetState& net_of(ModHost::Impl& impl) {
    return *impl.net;
}

// --- packing (§4.6) ----------------------------------------------------------------

void put_u32(std::string& out, const std::uint32_t v) {
    char b[4];
    std::memcpy(b, &v, 4);
    out.append(b, 4);
}

void put_f64(std::string& out, const double v) {
    char b[8];
    std::memcpy(b, &v, 8);
    out.append(b, 8);
}

void pack_value(lua_State* l, ModHost::Impl& impl, const int index, std::string& out, const int depth, const std::size_t most) {
    if (out.size() > most) raise(l, trf("net: the values are over %zu bytes", most));
    if (depth > 16) raise(l, tr("net: tables nested over 16 deep"));
    switch (lua_type(l, index)) {
    case LUA_TNIL: out += 'n'; return;
    case LUA_TBOOLEAN: out += lua_toboolean(l, index) ? 't' : 'f'; return;
    case LUA_TNUMBER:
        out += 'd';
        put_f64(out, lua_tonumber(l, index));
        return;
    case LUA_TSTRING: {
        std::size_t length = 0;
        const char* text = lua_tolstring(l, index, &length);
        out += 's';
        put_u32(out, static_cast<std::uint32_t>(length));
        out.append(text, length);
        return;
    }
    case LUA_TVECTOR: {
        const float* v = lua_tovector(l, index);
        out += 'w';
        for (int k = 0; k < 3; ++k) put_f64(out, v[k]);
        return;
    }
    case LUA_TUSERDATA: {
        double v[5];
        if (to_vector(l, index, v)) {
            out += 'v';
            for (int k = 0; k < 3; ++k) put_f64(out, v[k]);
            return;
        }
        if (to_location(l, index, v)) {
            out += 'l';
            for (int k = 0; k < 5; ++k) put_f64(out, v[k]);
            return;
        }
        if (const auto* h = to_handle(l, index)) {
            const auto& name = impl.kinds.at(static_cast<std::size_t>(h->kind)).name;
            out += 'h';
            put_u32(out, static_cast<std::uint32_t>(name.size()));
            out += name;
            put_f64(out, static_cast<double>(h->id));
            return;
        }
        raise(l, tr("net: this userdata cannot be sent (Vector, Location and handles can)"));
    }
    case LUA_TTABLE: {
        const int at = index < 0 ? lua_gettop(l) + index + 1 : index;
        std::uint32_t count = 0;
        lua_pushnil(l);
        while (lua_next(l, at) != 0) {
            ++count;
            lua_pop(l, 1);
        }
        out += '{';
        put_u32(out, count);
        lua_pushnil(l);
        while (lua_next(l, at) != 0) {
            const int key_type = lua_type(l, -2);
            if (key_type != LUA_TSTRING && key_type != LUA_TNUMBER) raise(l, tr("net: a table's keys are strings or numbers"));
            pack_value(l, impl, -2, out, depth + 1, most);
            pack_value(l, impl, -1, out, depth + 1, most);
            lua_pop(l, 1);
        }
        return;
    }
    default: raise(l, trf("net: a %s cannot be sent", luaL_typename(l, index)));
    }
}

std::string pack(lua_State* l, ModHost::Impl& impl, const int first, const std::size_t most) {
    const int top = lua_gettop(l);
    const int count = std::max(0, top - first + 1);
    if (count > 32) raise(l, tr("net: at most 32 values an event"));
    std::string out;
    out += static_cast<char>(count);
    for (int k = first; k <= top; ++k) pack_value(l, impl, k, out, 0, most);
    if (out.size() > most) raise(l, trf("net: the values are over %zu bytes", most));
    return out;
}

struct Reader {
    const std::string& in;
    std::size_t at = 0;
    bool ok = true;
    bool take(void* to, const std::size_t n) {
        if (at + n > in.size()) return ok = false;
        std::memcpy(to, in.data() + at, n);
        at += n;
        return true;
    }
    double f64() {
        double v = 0.0;
        take(&v, 8);
        return v;
    }
    std::uint32_t u32() {
        std::uint32_t v = 0;
        take(&v, 4);
        return v;
    }
};

// One value pushed; false (nothing pushed) when the bytes do not unpack.
bool unpack_value(lua_State* l, ModHost::Impl& impl, Reader& r, const int depth) {
    if (depth > 16 || r.at >= r.in.size()) return false;
    lua_checkstack(l, 4);
    const char tag = r.in[r.at++];
    switch (tag) {
    case 'n': lua_pushnil(l); return true;
    case 't': lua_pushboolean(l, 1); return true;
    case 'f': lua_pushboolean(l, 0); return true;
    case 'd': {
        const double v = r.f64();
        if (!r.ok) return false;
        lua_pushnumber(l, v);
        return true;
    }
    case 's': {
        const auto n = r.u32();
        if (!r.ok || r.at + n > r.in.size()) return false;
        lua_pushlstring(l, r.in.data() + r.at, n);
        r.at += n;
        return true;
    }
    case 'w': {
        const double x = r.f64(), y = r.f64(), z = r.f64();
        if (!r.ok) return false;
        lua_pushvector(l, static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
        return true;
    }
    case 'v': {
        const double x = r.f64(), y = r.f64(), z = r.f64();
        if (!r.ok) return false;
        push_vector(l, x, y, z);
        return true;
    }
    case 'l': {
        double v[5];
        for (auto& x : v) x = r.f64();
        if (!r.ok) return false;
        push_location(l, static_cast<int>(v[0]), static_cast<int>(v[1]), v[2], v[3], v[4]);
        return true;
    }
    case 'h': {
        const auto n = r.u32();
        if (!r.ok || r.at + n > r.in.size()) return false;
        const std::string name = r.in.substr(r.at, n);
        r.at += n;
        const double id = r.f64();
        if (!r.ok || !(id >= 0.0)) return false;
        const int kind = impl.host->handle_kind(name);
        if (kind < 0) lua_pushnil(l);
        else impl.host->push_handle(l, kind, static_cast<std::uint64_t>(id));
        return true;
    }
    case '{': {
        const auto count = r.u32();
        if (!r.ok || count > r.in.size()) return false;
        lua_createtable(l, 0, 0);
        for (std::uint32_t k = 0; k < count; ++k) {
            if (!unpack_value(l, impl, r, depth + 1)) {
                lua_pop(l, 1);
                return false;
            }
            if (!unpack_value(l, impl, r, depth + 1)) {
                lua_pop(l, 2);
                return false;
            }
            if (lua_isnil(l, -2) || (lua_isnumber(l, -2) && std::isnan(lua_tonumber(l, -2)))) {
                lua_pop(l, 2);
                continue;
            }
            lua_rawset(l, -3);
        }
        return true;
    }
    default: return false;
    }
}

// The values pushed; their count, -1 when they do not unpack (nothing left pushed).
int unpack(lua_State* l, ModHost::Impl& impl, const std::string& body) {
    if (body.empty()) return -1;
    Reader r{body};
    const int count = static_cast<unsigned char>(body[0]);
    r.at = 1;
    if (count > 32) return -1;
    for (int k = 0; k < count; ++k) {
        if (!unpack_value(l, impl, r, 0)) {
            lua_pop(l, k);
            return -1;
        }
    }
    if (r.at != body.size()) {
        lua_pop(l, count);
        return -1;
    }
    return count;
}

// --- net.Event ---------------------------------------------------------------------

// The NetEvent at 1 (the method's self): its declaration.
NetState::Declared& declared_of(lua_State* l) {
    auto& net = net_of(impl_of(l));
    const char* name = lua_tostring(l, lua_upvalueindex(2));
    const auto it = net.declared.find(name ? name : "");
    if (it == net.declared.end()) raise(l, tr("net: this event was declared by an old version of its mod"));
    return it->second;
}

void queue_out(ModHost::Impl& impl, NetMessage message) {
    auto& net = net_of(impl);
    if (!net.send) {
        if (!net.told_no_transport) {
            net.told_no_transport = true;
            impl.write(LogLevel::warning, trf("net: no way to the other side yet (%s): the mods' events are dropped", message.name.c_str()));
        }
        return;
    }
    auto& out = net.outgoing[message.to_all ? 0 : message.player];
    // Unreliable: the latest wins, an older one still waiting goes.
    if (message.unreliable) {
        std::erase_if(out.queue, [&](const NetMessage& m) { return m.unreliable && m.name == message.name && m.player == message.player; });
    }
    out.queue.push_back(std::move(message));
}

int net_fire_server(lua_State* l) {
    auto& impl = impl_of(l);
    (void)upvalue_mod(l);
    auto& d = declared_of(l);
    if (impl.side != Side::client) raise(l, tr("FireServer is the client's: the server fires FireClient, FireAll or FireNear"));
    auto body = pack(l, impl, 2, d.max_size);
    auto& net = net_of(impl);
    NetMessage m{.name = d.name, .body = std::move(body), .unreliable = d.unreliable};
    if (!net.send) {
        queue_out(impl, std::move(m)); // told once
        return 0;
    }
    net.send(std::move(m)); // a client's leave at once
    return 0;
}

int fire_to(lua_State* l, const std::uint64_t player, const bool all, const int first) {
    auto& impl = impl_of(l);
    (void)upvalue_mod(l);
    auto& d = declared_of(l);
    if (impl.side != Side::server) raise(l, tr("FireClient, FireAll and FireNear are the server's: the client fires FireServer"));
    auto body = pack(l, impl, first, d.max_size);
    queue_out(impl, {.name = d.name, .body = std::move(body), .player = player, .to_all = all, .unreliable = d.unreliable});
    return 0;
}

int net_fire_client(lua_State* l) {
    const auto* h = to_handle(l, 2);
    if (!h || impl_of(l).kinds.at(static_cast<std::size_t>(h->kind)).name != "Player") luaL_typeerror(l, 2, "Player");
    return fire_to(l, h->id, false, 3);
}

int net_fire_all(lua_State* l) {
    return fire_to(l, 0, true, 2);
}

int net_fire_near(lua_State* l) {
    auto& impl = impl_of(l);
    double centre[3];
    if (!to_vector(l, 2, centre)) luaL_typeerror(l, 2, "Vector");
    const double radius = luaL_checknumber(l, 3);
    if (!impl.world_data) return 0;
    for (const auto& p : impl.world_data->players()) {
        if (!p.connected || !p.position) continue;
        const double dx = p.position->x - centre[0], dy = p.position->y - centre[1], dz = p.position->z - centre[2];
        if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
        // Each player its own copy (the values packed each time: cheap next to sending).
        fire_to(l, p.id, false, 4);
    }
    return 0;
}

bool valid_name(const std::string_view name, const std::size_t most) {
    if (name.empty() || name.size() > most || name == "." || name == "..") return false;
    return std::all_of(name.begin(), name.end(), [](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    });
}

int net_event(lua_State* l) {
    auto& impl = impl_of(l);
    auto& mod = upvalue_mod(l);
    const std::string short_name = luaL_checkstring(l, 1);
    if (!valid_name(short_name, 64)) raise(l, tr("net.Event: a name of letters, digits, _, - and . (at most 64) expected"));
    NetState::Declared d;
    d.name = mod.id() + "/" + short_name;
    d.mod = mod.key;
    if (lua_istable(l, 2)) {
        lua_getfield(l, 2, "Unreliable");
        d.unreliable = lua_toboolean(l, -1) != 0;
        lua_getfield(l, 2, "MaxSize");
        if (!lua_isnil(l, -1)) {
            const double size = luaL_checknumber(l, -1);
            if (!(size >= 1.0 && size <= static_cast<double>(net_most_size))) raise(l, trf("net.Event: MaxSize from 1 to %zu bytes", net_most_size));
            d.max_size = static_cast<std::size_t>(size);
        }
        lua_getfield(l, 2, "MaxRate");
        if (!lua_isnil(l, -1)) {
            const double rate = luaL_checknumber(l, -1);
            if (!(rate > 0.0 && rate <= 1000.0)) raise(l, tr("net.Event: MaxRate above 0 and at most 1000 a second"));
            d.max_rate = rate;
        }
        lua_pop(l, 3);
    }
    auto& net = net_of(impl);
    auto it = net.declared.find(d.name);
    if (it == net.declared.end() || it->second.mod != mod.key) {
        std::size_t mine = 0;
        for (const auto& [_, e] : net.declared) mine += e.mod == mod.key;
        if (mine >= net_most_events) raise(l, trf("net.Event: at most %zu events a mod", net_most_events));
        if (it != net.declared.end()) {
            impl.drop_event(it->second.on_server);
            impl.drop_event(it->second.on_client);
            net.declared.erase(it);
        }
        d.on_server = impl.new_event("NetEvent.OnServer", EventSide::server);
        d.on_client = impl.new_event("NetEvent.OnClient", EventSide::client);
        it = net.declared.emplace(d.name, d).first;
    } else {
        // Declared again (shared/ by both sides' files): the first options stand.
    }
    const auto& e = it->second;
    lua_createtable(l, 0, 7);
    lua_pushlstring(l, e.name.data(), e.name.size());
    lua_setfield(l, -2, "Name");
    impl.push_event(l, e.on_server, mod.key);
    lua_setfield(l, -2, "OnServer");
    impl.push_event(l, e.on_client, mod.key);
    lua_setfield(l, -2, "OnClient");
    for (const auto& [name, f] : {std::pair{"FireServer", net_fire_server}, std::pair{"FireClient", net_fire_client}, std::pair{"FireAll", net_fire_all},
                                  std::pair{"FireNear", net_fire_near}}) {
        lua_pushnumber(l, static_cast<double>(mod.key));
        lua_pushlstring(l, e.name.data(), e.name.size());
        lua_pushcclosure(l, f, name, 2);
        lua_setfield(l, -2, name);
    }
    lua_setreadonly(l, -1, true);
    return 1;
}

// --- storage --------------------------------------------------------------------------

NetState::Values& values_of(ModHost::Impl& impl, Mod& mod, const bool save) {
    auto& net = net_of(impl);
    auto& v = (save ? net.save : net.player)[mod.id()];
    if (v.read) return v;
    v.read = true;
    const auto& folder = save ? net.storage.save_folder : net.storage.player_folder;
    if (folder.empty()) return v;
    const auto file = folder / (mod.id() + ".json5");
    std::ifstream in(file, std::ios::binary);
    if (!in) return v;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        impl.note(mod, LogLevel::warning, trf("storage: %s does not read (%s); it starts empty", file.generic_string().c_str(), parsed.error.c_str()));
        return v;
    }
    for (const auto& [key, value] : parsed.value->members) {
        const auto size = key.size() + core::json5::write(value, {.strict = true}).size();
        v.values[key] = {value, size};
        v.bytes += size;
    }
    return v;
}

void write_values(ModHost::Impl& impl, const std::string& id, NetState::Values& v, const fs::path& folder) {
    if (!v.dirty || folder.empty()) return;
    v.dirty = false;
    std::string text = "{\n";
    for (const auto& [key, value] : v.values) text += "  " + core::json5::quote(key) + ": " + core::json5::write(value.first, {.strict = true}) + ",\n";
    text += "}\n";
    net_of(impl).writer.push({.path = folder / (id + ".json5"), .kind = Writer::Kind::write, .text = std::move(text)});
}

// The scope at 1 (storage.Save or storage.Player, called with ':'): which, checked.
bool scope_is_save(lua_State* l, const char* what) {
    auto& impl = impl_of(l);
    const bool save = lua_tonumber(l, lua_upvalueindex(2)) != 0.0;
    if (save && impl.side != Side::server) raise(l, trf("%s is the server's (the saved game); the client has storage.Player", what));
    if (!save && impl.side != Side::client) raise(l, trf("%s is the client's (the player's settings); the server has storage.Save", what));
    const auto& folder = save ? net_of(impl).storage.save_folder : net_of(impl).storage.player_folder;
    if (folder.empty()) raise(l, trf("%s: this side keeps no such storage", what));
    return save;
}

int storage_get(lua_State* l) {
    auto& mod = upvalue_mod(l);
    const bool save = scope_is_save(l, "storage:Get");
    auto& v = values_of(impl_of(l), mod, save);
    const auto it = v.values.find(luaL_checkstring(l, 2));
    if (it == v.values.end()) lua_pushnil(l);
    else push_json5(l, it->second.first);
    return 1;
}

int storage_set(lua_State* l) {
    auto& impl = impl_of(l);
    auto& mod = upvalue_mod(l);
    const bool save = scope_is_save(l, "storage:Set");
    const std::string key = luaL_checkstring(l, 2);
    if (key.empty() || key.size() > 256) raise(l, tr("storage:Set: a key of 1 to 256 bytes expected"));
    if (lua_isnoneornil(l, 3)) raise(l, tr("storage:Set: a value expected (storage:Remove takes one away)"));
    const auto text = encode_json5(l, 3, true, false);
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) raise(l, trf("storage:Set: the value is not JSON (%s)", parsed.error.c_str()));
    auto& v = values_of(impl, mod, save);
    const std::size_t size = key.size() + text.size();
    const std::size_t before = v.values.contains(key) ? v.values[key].second : 0;
    const std::size_t most = save ? save_most : player_most;
    if (v.bytes - before + size > most) raise(l, trf("storage:Set: over the %zu bytes of this storage", most));
    v.bytes = v.bytes - before + size;
    v.values[key] = {*parsed.value, size};
    v.dirty = true;
    return 0;
}

int storage_remove(lua_State* l) {
    auto& mod = upvalue_mod(l);
    const bool save = scope_is_save(l, "storage:Remove");
    auto& v = values_of(impl_of(l), mod, save);
    if (const auto it = v.values.find(luaL_checkstring(l, 2)); it != v.values.end()) {
        v.bytes -= std::min(v.bytes, it->second.second);
        v.values.erase(it);
        v.dirty = true;
    }
    return 0;
}

int storage_keys(lua_State* l) {
    auto& mod = upvalue_mod(l);
    const bool save = scope_is_save(l, "storage:Keys");
    auto& v = values_of(impl_of(l), mod, save);
    lua_createtable(l, static_cast<int>(v.values.size()), 0);
    int n = 0;
    for (const auto& [key, _] : v.values) {
        lua_pushlstring(l, key.data(), key.size());
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

// storage.Server: the mod's files on the server (permission files).
struct ServerFile {
    Mod* mod;
    fs::path folder;
    std::string name;
};

ServerFile server_file(lua_State* l, const char* what, const bool named = true) {
    auto& impl = impl_of(l);
    auto& mod = upvalue_mod(l);
    if (impl.side != Side::server) raise(l, trf("%s is the server's", what));
    if (!mod.source.manifest.has(Permission::files)) raise(l, tr("the mod has no permission 'files' (mod.json5)"));
    const auto& root = net_of(impl).storage.server_files;
    if (root.empty()) raise(l, trf("%s: this server keeps no files for mods", what));
    ServerFile f{&mod, root / mod.id(), {}};
    if (named) {
        f.name = luaL_checkstring(l, 2);
        if (!valid_name(f.name, 128)) raise(l, trf("%s: a file name of letters, digits, _, - and . (no folders, at most 128) expected", what));
    }
    return f;
}

NetState::Files& files_of(ModHost::Impl& impl, const ServerFile& f) {
    auto& files = net_of(impl).files[f.mod->id()];
    if (files.scanned) return files;
    files.scanned = true;
    std::error_code ec;
    for (fs::directory_iterator it(f.folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const auto size = it->file_size(ec);
        files.sizes[it->path().filename().string()] = size;
        files.used += size;
    }
    return files;
}

int server_read(lua_State* l) {
    auto& impl = impl_of(l);
    const auto f = server_file(l, "storage.Server:Read");
    const auto path = f.folder / f.name;
    net_of(impl).writer.flush(path); // what this mod queued for it first
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        lua_pushnil(l);
        return 1;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    lua_pushlstring(l, text.data(), text.size());
    return 1;
}

void server_write(lua_State* l, const bool append) {
    auto& impl = impl_of(l);
    const auto f = server_file(l, append ? "storage.Server:Append" : "storage.Server:Write");
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 3, &length);
    auto& files = files_of(impl, f);
    const std::uint64_t before = files.sizes.contains(f.name) ? files.sizes[f.name] : 0;
    const std::uint64_t after = append ? before + length : length;
    if (after > server_file_most) raise(l, trf("storage.Server: %s would be over %zu bytes", f.name.c_str(), server_file_most));
    if (files.used - before + after > server_mod_most)
        raise(l, trf("storage.Server: the mod's files would be over %llu bytes", static_cast<unsigned long long>(server_mod_most)));
    auto& writer = net_of(impl).writer;
    if (writer.pending_bytes() + length > server_pending_most)
        raise(l, trf("storage.Server: over %zu bytes wait to be written; write less often", server_pending_most));
    files.used = files.used - before + after;
    files.sizes[f.name] = after;
    writer.push({.path = f.folder / f.name, .kind = append ? Writer::Kind::append : Writer::Kind::write, .text = std::string(text, length)});
}

int server_write_file(lua_State* l) {
    server_write(l, false);
    return 0;
}

int server_append(lua_State* l) {
    server_write(l, true);
    return 0;
}

int server_remove(lua_State* l) {
    auto& impl = impl_of(l);
    const auto f = server_file(l, "storage.Server:Remove");
    auto& files = files_of(impl, f);
    if (const auto it = files.sizes.find(f.name); it != files.sizes.end()) {
        files.used -= std::min(files.used, it->second);
        files.sizes.erase(it);
    }
    net_of(impl).writer.push({.path = f.folder / f.name, .kind = Writer::Kind::remove});
    return 0;
}

int server_list(lua_State* l) {
    auto& impl = impl_of(l);
    const auto f = server_file(l, "storage.Server:List", false);
    const auto& files = files_of(impl, f);
    lua_createtable(l, static_cast<int>(files.sizes.size()), 0);
    int n = 0;
    for (const auto& [name, _] : files.sizes) {
        lua_pushlstring(l, name.data(), name.size());
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

void push_scope(lua_State* l, Mod& mod, const std::initializer_list<std::pair<const char*, lua_CFunction>> functions, const double which) {
    lua_createtable(l, 0, static_cast<int>(functions.size()));
    for (const auto& [name, f] : functions) {
        lua_pushnumber(l, static_cast<double>(mod.key));
        lua_pushnumber(l, which);
        lua_pushcclosure(l, f, name, 2);
        lua_setfield(l, -2, name);
    }
    lua_setreadonly(l, -1, true);
}

} // namespace

// --- the host's side --------------------------------------------------------------------

void open_net(ModHost::Impl& impl) {
    impl.net = std::make_shared<NetState>();
}

void push_net(lua_State* l, ModHost::Impl&, Mod& mod) {
    lua_createtable(l, 0, 1);
    set_function(l, "Event", net_event, &mod);
    freeze_module(l, "net");
}

void push_storage(lua_State* l, ModHost::Impl&, Mod& mod) {
    lua_createtable(l, 0, 3);
    push_scope(l, mod, {{"Get", storage_get}, {"Set", storage_set}, {"Remove", storage_remove}, {"Keys", storage_keys}}, 1.0);
    lua_setfield(l, -2, "Save");
    push_scope(l, mod, {{"Get", storage_get}, {"Set", storage_set}, {"Remove", storage_remove}, {"Keys", storage_keys}}, 0.0);
    lua_setfield(l, -2, "Player");
    push_scope(l, mod, {{"Read", server_read}, {"Write", server_write_file}, {"Append", server_append}, {"Remove", server_remove}, {"List", server_list}},
               0.0);
    lua_setfield(l, -2, "Server");
    freeze_module(l, "storage");
}

void net_slot(ModHost::Impl& impl) {
    auto& net = net_of(impl);
    for (const auto& error : net.writer.take_errors()) impl.write(LogLevel::error, trf("storage: %s could not be written", error.c_str()));
    if (net.incoming_dropped > 0) {
        impl.write(LogLevel::warning, trf("net: %zu events dropped: over %zu waiting", net.incoming_dropped, net_incoming_most));
        net.incoming_dropped = 0;
    }
    // The player's settings: written at most every 2 s.
    if (impl.side == Side::client && Clock::now() - net.player_written > std::chrono::seconds(2)) {
        bool any = false;
        for (auto& [id, v] : net.player) {
            any = any || v.dirty;
            write_values(impl, id, v, net.storage.player_folder);
        }
        if (any) net.player_written = Clock::now();
    }
    auto messages = std::exchange(net.incoming, {});
    for (auto& m : messages) {
        const auto it = net.declared.find(m.name);
        if (it == net.declared.end()) continue; // no mod here declared it
        const auto& d = it->second;
        if (impl.side == Side::server) {
            // §6.8: size and rate checked before the handler.
            auto& bucket = net.rate[{m.player, m.name}];
            const auto now = Clock::now();
            if (!bucket.started) {
                bucket.started = true;
                bucket.tokens = d.max_rate;
                bucket.filled = now;
            }
            bucket.tokens = std::min(d.max_rate, bucket.tokens + std::chrono::duration<double>(now - bucket.filled).count() * d.max_rate);
            bucket.filled = now;
            const bool too_big = m.body.size() > d.max_size + 1;
            const bool too_fast = bucket.tokens < 1.0;
            if (too_big || too_fast) {
                ++bucket.dropped;
                if (now - bucket.told > std::chrono::seconds(5)) {
                    bucket.told = now;
                    impl.write(LogLevel::warning, too_big ? trf("net: %s from player %llu over its %zu bytes: dropped (%zu so far)", m.name.c_str(),
                                                                static_cast<unsigned long long>(m.player), d.max_size, bucket.dropped)
                                                          : trf("net: %s from player %llu over its %g a second: dropped (%zu so far)", m.name.c_str(),
                                                                static_cast<unsigned long long>(m.player), d.max_rate, bucket.dropped));
                }
                continue;
            }
            bucket.tokens -= 1.0;
        }
        const int player_kind = impl.host->handle_kind("Player");
        impl.fire(impl.side == Side::server ? d.on_server : d.on_client, [&](lua_State* l) {
            int base = 0;
            if (impl.side == Side::server) {
                impl.host->push_handle(l, player_kind, m.player);
                base = 1;
            }
            const int n = unpack(l, impl, m.body);
            return n < 0 ? base : base + n;
        });
    }
}

void net_mod_gone(ModHost::Impl& impl, Mod& mod) {
    if (!impl.net) return;
    auto& net = net_of(impl);
    std::erase_if(net.declared, [&](const auto& e) {
        if (e.second.mod != mod.key) return false;
        impl.drop_event(e.second.on_server);
        impl.drop_event(e.second.on_client);
        return true;
    });
}

// The game saved or the host unloading: the values written and waited
// for (small files); unloading waits for the mods' files too.
void storage_write_all(ModHost::Impl& impl, const bool everything) {
    if (!impl.net) return;
    auto& net = net_of(impl);
    for (auto& [id, v] : net.save) write_values(impl, id, v, net.storage.save_folder);
    for (auto& [id, v] : net.player) write_values(impl, id, v, net.storage.player_folder);
    if (everything) {
        net.writer.flush();
        return;
    }
    for (const auto& [id, v] : net.save) net.writer.flush(net.storage.save_folder / (id + ".json5"));
    for (const auto& [id, v] : net.player) net.writer.flush(net.storage.player_folder / (id + ".json5"));
}

void ModHost::set_net(std::function<void(NetMessage)> send) {
    impl_->net->send = std::move(send);
}

void ModHost::receive(NetMessage message) {
    auto& net = *impl_->net;
    if (net.incoming.size() >= net_incoming_most) {
        ++net.incoming_dropped;
        return;
    }
    net.incoming.push_back(std::move(message));
}

void ModHost::player_left(const std::uint64_t player) {
    auto& net = *impl_->net;
    net.outgoing.erase(player);
    std::erase_if(net.rate, [player](const auto& r) { return r.first.first == player; });
}

void ModHost::end_tick(const double real_dt) {
    // The forms' models changed this tick (stage 3), sent as net's events
    // are; the world's objects' changes (stage 4) before the events, so an
    // event fired after a write comes after it.
    view_end_tick(*impl_);
    objects_end_tick(*impl_, real_dt);
    auto& net = *impl_->net;
    if (!net.send) {
        net.outgoing.clear();
        return;
    }
    for (auto& [player, out] : net.outgoing) {
        out.budget = std::min(net_player_bytes, out.budget + std::max(0.0, real_dt) * net_player_bytes);
        while (!out.queue.empty() && out.budget >= static_cast<double>(out.queue.front().body.size())) {
            out.budget -= static_cast<double>(out.queue.front().body.size());
            net.send(std::move(out.queue.front()));
            out.queue.pop_front();
        }
        // A queue that cannot drain: unreliable ones go first, then the oldest past 4 MB.
        std::size_t waiting = 0;
        for (const auto& m : out.queue) waiting += m.body.size();
        if (waiting > (4u << 20)) {
            std::erase_if(out.queue, [](const NetMessage& m) { return m.unreliable; });
            while (!out.queue.empty() && waiting > (4u << 20)) {
                waiting -= out.queue.front().body.size();
                out.queue.pop_front();
            }
        }
    }
}

void ModHost::set_storage(StorageOptions options) {
    impl_->net->storage = std::move(options);
}

void ModHost::save_storage() {
    storage_write_all(*impl_, false);
}

} // namespace openrts::mods
