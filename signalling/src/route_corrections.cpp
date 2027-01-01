// openRTS's corrections of a route's stations (route_corrections.hpp).

#include <openrts/signalling/route_corrections.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <charconv>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

// "tile x,tile z,uid"
std::optional<RouteCorrections::Place> place_from(const std::string_view text) {
    RouteCorrections::Place p;
    const auto a = text.find(','), b = a == std::string_view::npos ? a : text.find(',', a + 1);
    if (b == std::string_view::npos) return std::nullopt;
    const auto whole = [](const std::string_view s, auto& out) {
        const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
        return r.ec == std::errc{} && r.ptr == s.data() + s.size();
    };
    if (!whole(text.substr(0, a), p.tile_x) || !whole(text.substr(a + 1, b - a - 1), p.tile_z) || !whole(text.substr(b + 1), p.uid)) return std::nullopt;
    return p;
}

std::string text_of(const RouteCorrections::Place& p) {
    return std::to_string(p.tile_x) + "," + std::to_string(p.tile_z) + "," + std::to_string(p.uid);
}

} // namespace

std::optional<RouteCorrections> parse_route_corrections(const std::string_view text, std::string* error) {
    const auto fail = [&](std::string what) {
        if (error) *error = std::move(what);
        return std::optional<RouteCorrections>();
    };
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) return fail(parsed.error);
    const auto& root = *parsed.value;
    if (!root.is_object()) return fail("not an object");
    RouteCorrections out;
    for (const auto& [key, value] : root.members) {
        if (key != "trap_switches") return fail("\"" + key + "\" (" + value.where() + ") is not known (trap_switches)");
        if (!value.is_object()) return fail("trap_switches: not an object (" + value.where() + ")");
        for (const auto& [station, places] : value.members) {
            const auto what = "trap_switches: station \"" + station + "\" (" + places.where() + ")";
            if (!places.is_array() || places.items.empty()) return fail(what + ": a list of \"tile x,tile z,uid\"");
            auto& list = out.trap_switches[station];
            for (const auto& item : places.items) {
                const auto place = item.is_string() ? place_from(item.string) : std::nullopt;
                if (!place) return fail(what + ": a junction's \"tile x,tile z,uid\"");
                if (std::find(list.begin(), list.end(), *place) == list.end()) list.push_back(*place);
            }
        }
    }
    return out;
}

std::string route_corrections_path(const std::string_view route) {
    const auto slash = route.find_last_of("/\\");
    const auto name = slash == std::string_view::npos ? route : route.substr(slash + 1);
    return "GLOBAL/OPENRTS/SIGNALLING/" + std::string(name) + ".json5";
}

RouteCorrections load_route_corrections(const core::Vfs& vfs, const std::string_view route, std::vector<std::string>* notes) {
    const auto name = route_corrections_path(route);
    const auto path = core::VirtualPath::parse(name);
    if (!path || !vfs.exists(*path)) return {};
    std::string error;
    if (const auto text = vfs.read(*path, &error))
        if (auto read = parse_route_corrections(*text, &error)) return std::move(*read);
    if (notes) notes->push_back(name + ": " + error);
    return {};
}

std::vector<std::string> mark_trap_switches(RouteTrack& t, const RouteCorrections& corrections) {
    std::vector<std::string> notes;
    // A way of the switch that is nothing but a short dead end.
    const auto dead_end = [&](const std::uint32_t v, const std::uint32_t p) {
        if (p == no_piece || p >= t.pieces.size()) return false;
        const auto& piece = t.pieces[p];
        const auto far = piece.a == v ? piece.b : piece.a;
        if (far == v || far >= t.nodes.size() || t.nodes[far].junction || t.nodes[far].count != 1 || piece.length > longest_trap) return false;
        return std::none_of(t.signals.begin(), t.signals.end(), [&](const RouteTrack::Signal& s) { return s.piece == p && !s.name.empty(); });
    };
    for (const auto& [station, places] : corrections.trap_switches)
        for (const auto& place : places) {
            const auto found = std::find_if(t.nodes.begin(), t.nodes.end(), [&](const RouteTrack::Node& n) {
                return n.junction && n.tile_x == place.tile_x && n.tile_z == place.tile_z && n.uid == place.uid;
            });
            if (found == t.nodes.end()) {
                notes.push_back(trf("the trap switch of «%s» (%s) is not on this map", station.c_str(), text_of(place).c_str()));
                continue;
            }
            const auto v = static_cast<std::uint32_t>(found - t.nodes.begin());
            const bool one = dead_end(v, found->pieces[1]), other = dead_end(v, found->pieces[2]);
            if (one == other) {
                notes.push_back(trf("the trap switch of «%s» (%s) has no short dead end on one of its sides here: it stays an ordinary one",
                                    station.c_str(), text_of(place).c_str()));
                continue;
            }
            found->trap = one ? 1 : 2;
        }
    return notes;
}

} // namespace openrts::signalling
