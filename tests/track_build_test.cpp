// The track scene built into a track database (docs/editor.md, stage 4,
// part 6): a network laid in the editor (an alignment with transitions and
// a grade, a turnout, a straight, a straight laid the other way, an
// alignment on the diverging heel) makes one junction, three vector nodes
// and three ends; its sections lie on the curves within half a millimetre
// and follow the profile; the game's network takes it without issues, and
// a traveller runs every path through it with no gap over a millimetre;
// the numbers stay when built again and when track is added, a new one is
// never an old one; an item stays on its node, is put again where its
// track moved and is told lost where its track is gone; track_ids.json5
// reads back the same. The library (part 7): a shape saved as an own
// piece's file, laid by its file with no model: a TrackShape of the
// route's own for its junction (its main route), drawn as its paths;
// every object found on its node. The objects on the track (stage 5):
// signals built into their items where their attachments put them.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <set>
#include <string>

#include <glm/gtc/quaternion.hpp>

#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/simulation/track_geometry.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/check.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/library.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/turnout.hpp>

using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

constexpr double pi = std::numbers::pi;

formats::TrackSectionLibrary library() {
    formats::TrackSectionLibrary l;
    l.sections[1] = {.index = 1, .gauge = 1.5f, .length = 10.0f};
    l.sections[2] = {.index = 2, .gauge = 1.5f, .length = 26.18f, .radius = 300.0f, .angle_degrees = 5.0f, .curved = true};
    formats::TrackShapeDefinition straight;
    straight.index = 1;
    straight.file_name = "straight.s";
    straight.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {1}}};
    l.shapes[1] = straight;
    formats::TrackShapeDefinition turnout;
    turnout.index = 7;
    turnout.file_name = "turnout.s";
    turnout.main_route = 0;
    turnout.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {1}}, {{0.0f, 0.0f, 0.0f}, 0.0f, {2}}};
    l.shapes[7] = turnout;
    return l;
}

const glm::vec3 up(0.0f, 1.0f, 0.0f);

struct Laid {
    scene::Scene scene;
    scene::Object* line = nullptr;
    scene::Object* turnout = nullptr;
    scene::Object* s1 = nullptr;
    scene::Object* s2 = nullptr;
    scene::Object* diverging = nullptr;
};

void lay(Laid& laid, const track::PieceSource& pieces) {
    auto& s = laid.scene;
    auto& line = s.create("line");
    auto& a = line.add<track::TrackAlignment>();
    a.points = {{{0.0, 0.0}}, {{0.0, 150.0}, 500.0, 30.0, 30.0}, {{100.0, 400.0}}};
    a.profile = {{0.0, 0.0, 0.0}, {200.0, 2.0, 0.0}};
    laid.line = &line;
    const auto end = track::alignment_connectors(track::AlignmentShape(a), line.transform())[1];
    const auto piece = [&](const char* name, const glm::dvec3& at, const double heading, const std::uint32_t shape) -> scene::Object& {
        auto& o = s.create(name);
        o.transform().position = at;
        o.transform().rotation = glm::angleAxis(static_cast<float>(heading), up);
        o.add<track::TrackPiece>().msts_shape = shape;
        return o;
    };
    auto& t = piece("turnout", end.position, end.heading, 7);
    laid.turnout = &t;
    track::join(line, 1, t, 0);
    const auto heels = track::piece_connectors(*pieces(*t.get<track::TrackPiece>()), t.transform());
    // The straight heel and the diverging one.
    std::uint32_t straight = 1, diverging = 2;
    if (std::abs(std::remainder(heels[1].heading - end.heading, 2.0 * pi)) > std::abs(std::remainder(heels[2].heading - end.heading, 2.0 * pi)))
        std::swap(straight, diverging);
    auto& s1 = piece("straight", heels[straight].position, heels[straight].heading, 1);
    laid.s1 = &s1;
    track::join(t, straight, s1, 0);
    // The next straight laid the other way: its end at the first's end.
    const glm::dvec3 ahead{std::sin(heels[straight].heading), 0.0, std::cos(heels[straight].heading)};
    auto& s2 = piece("backwards", heels[straight].position + ahead * 20.0, heels[straight].heading + pi, 1);
    laid.s2 = &s2;
    track::join(s1, 1, s2, 1);
    auto& d = s.create("diverging");
    d.transform().position = heels[diverging].position;
    d.transform().rotation = glm::angleAxis(static_cast<float>(heels[diverging].heading), up);
    d.add<track::TrackAlignment>().points = {{{0.0, 0.0}}, {{0.0, 50.0}}};
    laid.diverging = &d;
    track::join(t, diverging, d, 0);
}

formats::TrackSectionLibrary with_own(const formats::TrackSectionLibrary& base, const track::BuiltTrack& built) {
    auto l = base;
    l.merge(formats::parse_track_sections(built.sections_text));
    return l;
}

simulation::TrackPoint end_of(const formats::TrackNode& node, const formats::TrackSectionLibrary& l, const bool last) {
    const auto& v = last ? node.sections.back() : node.sections.front();
    const auto* d = l.section(v.section);
    return simulation::evaluate_section(v, *d, last ? d->length : 0.0);
}

// A traveller from the trunk's far end along the selected branches to an
// end: every half metre's pose half a metre from the last.
double run(simulation::TrackNetwork& network, const std::uint32_t node, double& driven) {
    simulation::TrackTraveller t(network, node, 0.0, true);
    auto last = t.pose();
    double worst = 0.0;
    driven = 0.0;
    for (int i = 0; i < 4000; ++i) {
        const auto r = t.move(0.5);
        const auto now = t.pose();
        worst = (std::max)(worst, std::abs(simulation::distance(last, now) - r.moved));
        driven += r.moved;
        last = now;
        if (!r.ok()) break;
    }
    return worst;
}

void network() {
    const auto l = library();
    const auto shared = std::make_shared<const formats::TrackSectionLibrary>(l);
    const auto pieces = track::msts_piece_source(shared);
    Laid laid;
    lay(laid, pieces);
    const auto built = track::build_track({.scene = &laid.scene, .pieces = pieces, .sections = &l});
    check(built.ok() && built.issues.empty(), "built with no issues");
    const auto& st = built.stats;
    check(st.vector_nodes == 3 && st.junctions == 1 && st.ends == 3, "three vector nodes, a junction, three ends");
    check(st.fit_deviation <= 0.0005, "the arcs within half a millimetre of the transitions (" + std::to_string(st.fit_deviation) + " m)");
    check(st.own_sections > 0, "the alignments' own sections");
    const auto all = with_own(l, built);
    // Continuous along every node, and at the junction.
    double gap = 0.0;
    const formats::TrackNode* junction = nullptr;
    for (const auto& node : built.database.nodes) {
        if (node.kind == formats::TrackNodeKind::junction) junction = &node;
        if (node.kind != formats::TrackNodeKind::vector) continue;
        for (std::size_t i = 0; i + 1 < node.sections.size(); ++i) {
            const auto* d = all.section(node.sections[i].section);
            check(d != nullptr, "every section in the library");
            if (!d) continue;
            gap = (std::max)(gap, simulation::distance(simulation::evaluate_section(node.sections[i], *d, d->length),
                                                       simulation::section_start(node.sections[i + 1])));
        }
    }
    check(gap < 0.001, "sections joined within a millimetre (" + std::to_string(gap) + " m)");
    check(junction && junction->pins.size() == 3 && junction->junction_shape == 7, "the junction: a trunk and two branches, its shape");
    if (junction) {
        // Each pinned node's end there at the same place.
        std::vector<simulation::TrackPoint> ends;
        for (const auto& pin : junction->pins) {
            const auto* v = built.database.node(pin.node);
            if (v && v->kind == formats::TrackNodeKind::vector) {
                // The pinned end: the vector's start when its pin to the
                // junction is its first.
                const bool start = v->pins.front().node == junction->index;
                ends.push_back(end_of(*v, all, !start));
            }
        }
        double apart = 0.0;
        for (const auto& e : ends) apart = (std::max)(apart, simulation::distance(e, ends.front()));
        check(ends.size() == 3 && apart < 0.001, "the junction's three nodes meet within a millimetre");
    }
    // The heights: the line's grade (10 per mille for 200 m) within 5 mm.
    {
        const track::AlignmentShape shape(*laid.line->get<track::TrackAlignment>());
        double off = 0.0;
        for (const auto& node : built.database.nodes) {
            if (node.kind != formats::TrackNodeKind::vector) continue;
            for (const auto& v : node.sections) {
                if (v.world_uid == 0) continue;
                const auto at = simulation::section_start(v);
                const glm::dvec3 p{at.tile_x * 2048.0 + at.x, at.y, at.tile_z * 2048.0 + at.z};
                // Its nearest point of the line.
                double best = 1e9, height = 0.0;
                for (double c = 0.0; c <= 420.0; c += 0.25) {
                    const auto q = track::alignment_pose(shape, laid.line->transform(), c);
                    const double d = glm::length(glm::dvec2(q.position.x - p.x, q.position.z - p.z));
                    if (d < best) {
                        best = d;
                        height = q.position.y;
                    }
                }
                if (best < 0.01) off = (std::max)(off, std::abs(height - p.y));
            }
        }
        check(off < 0.005, "the line's heights by its profile within 5 mm (" + std::to_string(off) + " m)");
    }
    // The game's network and a traveller along both branches.
    simulation::TrackNetwork net(built.database, all);
    check(net.issues().empty(), "the network has no issues");
    std::uint32_t trunk = 0;
    for (const auto& node : built.database.nodes)
        if (node.kind == formats::TrackNodeKind::vector && junction && node.pins.size() == 2
            && built.database.node(node.pins.front().node)->kind == formats::TrackNodeKind::end && node.pins.back().node == junction->index)
            trunk = node.index;
    check(trunk != 0, "the line runs from an end to the junction");
    double driven = 0.0;
    const auto first = run(net, trunk, driven);
    const double main_length = driven;
    if (junction) check(net.throw_junction(junction->index, 1), "the switch thrown");
    const auto second = run(net, trunk, driven);
    check(first < 0.001 && second < 0.001, "the traveller runs both ways through with no gap over a millimetre (" + std::to_string(first) + ", "
                                               + std::to_string(second) + " m)");
    check(main_length > 400.0 && driven > 400.0 && std::abs(main_length - driven) > 1.0, "both branches run to their ends");

    // Numbers: the same again; the branch extended keeps its number; a
    // piece apart gets new ones, past every number given.
    const auto again = track::build_track({.scene = &laid.scene, .pieces = pieces, .sections = &l, .ids = built.ids});
    check(formats::write_track_database(again.database) == formats::write_track_database(built.database), "built again the same");
    std::string error;
    const auto read = track::load_track_ids(track::save_track_ids(built.ids), error);
    check(read && *read == built.ids, "track_ids.json5 read back the same");
    const auto branch_number = [&](const track::BuiltTrack& b) -> std::uint32_t {
        for (const auto& node : b.database.nodes)
            if (node.kind == formats::TrackNodeKind::junction && node.pins.size() == 3) return node.pins[1].node;
        return 0;
    };
    auto& s3 = laid.scene.create("one more");
    const auto end = track::piece_connectors(*pieces(*laid.s2->get<track::TrackPiece>()), laid.s2->transform())[0];
    s3.transform().position = end.position;
    s3.transform().rotation = glm::angleAxis(static_cast<float>(end.heading), up);
    s3.add<track::TrackPiece>().msts_shape = 1;
    track::join(*laid.s2, 0, s3, 0);
    auto& apart = laid.scene.create("apart");
    apart.transform().position = {500.0, 0.0, 0.0};
    apart.add<track::TrackPiece>().msts_shape = 1;
    const auto more = track::build_track({.scene = &laid.scene, .pieces = pieces, .sections = &l, .ids = built.ids});
    std::size_t kept = 0, fresh = 0;
    for (const auto& [key, n] : more.ids.nodes) {
        if (const auto it = built.ids.nodes.find(key); it != built.ids.nodes.end()) kept += it->second == n;
        else fresh += n >= built.ids.next;
    }
    check(branch_number(more) != 0 && branch_number(more) == branch_number(built), "the branch extended keeps its number");
    check(kept >= 6 && fresh == 3 && more.ids.next == built.ids.next + 3,
          "the others keep theirs, the piece apart three new ones past them (" + std::to_string(kept) + ", " + std::to_string(fresh) + ")");
    laid.scene.destroy(apart);

    // Items on a converted route's nodes: one kept, one put again, one lost.
    auto original = built.database;
    const auto branch = original.node(junction ? junction->pins[1].node : 0);
    const auto diverging_node = original.node(junction ? junction->pins[2].node : 0);
    check(branch && diverging_node, "the branches");
    if (!branch || !diverging_node) return;
    const auto item = [&](const std::uint32_t id, const formats::TrackNode& node, const double offset) {
        formats::TrackItem it;
        it.id = id;
        it.kind = formats::TrackItemKind::signal;
        it.keyword = "SignalItem";
        it.distance = static_cast<float>(offset);
        const auto p = [&] {
            double left = offset;
            for (const auto& v : node.sections) {
                const auto* d = all.section(v.section);
                if (left <= d->length) return simulation::evaluate_section(v, *d, left);
                left -= d->length;
            }
            return end_of(node, all, true);
        }();
        it.has_position = true;
        it.tile_x = p.tile_x;
        it.tile_z = p.tile_z;
        it.x = static_cast<float>(p.x);
        it.y = static_cast<float>(p.y);
        it.z = static_cast<float>(p.z);
        if (original.items.size() <= id) original.items.resize(id + 1);
        original.items[id] = it;
        original.nodes[node.index].items.push_back(id);
    };
    item(1, *branch, 5.0);
    item(2, *branch, 25.0);
    item(3, *diverging_node, 20.0);
    // The second straight taken away (the branch shorter: its items put
    // again, the one past its end lost), the diverging alignment as it was.
    laid.scene.destroy(s3);
    track::unjoin(laid.scene, *laid.s1, 1);
    laid.scene.destroy(*laid.s2);
    // (The library with the first build's own sections, as a converted
    // route's tsection.dat has its own.)
    const auto cut = track::build_track({.scene = &laid.scene, .pieces = pieces, .sections = &all, .original = &original, .ids = built.ids});
    check(cut.stats.items == 3 && cut.stats.items_kept == 1 && cut.stats.items_moved == 1 && cut.stats.items_lost == 1,
          "an item kept, one put again, one lost (" + std::to_string(cut.stats.items_kept) + ", " + std::to_string(cut.stats.items_moved) + ", "
              + std::to_string(cut.stats.items_lost) + ")");
    std::set<std::uint32_t> on;
    for (const auto& node : cut.database.nodes)
        for (const auto id : node.items) on.insert(id);
    check(on == std::set<std::uint32_t>{1, 3}, "the lost one on no node, the others on theirs");
    bool told = false;
    for (const auto& i : cut.issues) told = told || (i.kind == track::TrackBuildIssueKind::item_lost && i.item == 2);
    check(told, "the lost item told");
}

} // namespace

// The library's own pieces (part 7): a turnout of its own file, its main
// route the diverging one, laid with no model.
void own_pieces() {
    const auto l = library();
    // Its file made of shape 7, then changed: its own name, its main route.
    std::string error;
    const auto text = track::shape_piece_text(*l.shape(7), l, error);
    check(error.empty() && !text.empty(), "a shape saved as a piece's file: " + error);
    auto loaded = track::load_piece(text);
    check(loaded.ok() && loaded.piece.name == "turnout" && loaded.piece.paths.size() == 2, "read back, named after the shape's file");
    loaded.piece.main_route = 1;
    loaded.piece.model = {};
    auto own = std::make_shared<track::OwnPieces>();
    own->emplace(track::piece_key("Track/R65_1_11.trackpiece.json5"), std::make_shared<const track::TrackPieceDefinition>(loaded.piece));
    check(track::piece_key("./Track\\R65_1_11.TrackPiece.json5") == "track/r65_1_11.trackpiece.json5", "a piece's key");
    check(track::is_piece_file("a.TRACKPIECE.json5") && !track::is_piece_file("a.scene.json5"), "piece files by their name");
    check(track::new_piece_path("A1t:10?", {"track/a1t_10_.trackpiece.json5"}) == "Track/A1t_10__2.trackpiece.json5", "a new piece's file numbered");
    const auto shared = std::make_shared<const formats::TrackSectionLibrary>(l);
    const auto pieces = track::library_piece_source(shared, own);
    {
        track::TrackPiece missing;
        missing.piece.path = "Track/none.trackpiece.json5";
        missing.msts_shape = 1;
        const auto found = pieces(missing);
        check(found && found->paths.size() == 1, "a piece whose file is not there: its shape");
    }
    // A straight, the own turnout at its end, a straight on each branch.
    scene::Scene s;
    auto& a = s.create("a");
    a.add<track::TrackPiece>().msts_shape = 1;
    auto& t = s.create("own turnout");
    t.transform().position = {0.0, 0.0, 10.0};
    t.add<track::TrackPiece>().piece.path = "Track/R65_1_11.trackpiece.json5";
    track::join(a, 1, t, 0);
    const auto heels = track::piece_connectors(*pieces(*t.get<track::TrackPiece>()), t.transform());
    check(heels.size() == 3, "the own turnout's three connectors");
    if (heels.size() != 3) return;
    for (std::uint32_t c = 1; c <= 2; ++c) {
        auto& b = s.create(c == 1 ? "b1" : "b2");
        b.transform().position = heels[c].position;
        b.transform().rotation = glm::angleAxis(static_cast<float>(heels[c].heading), up);
        b.add<track::TrackPiece>().msts_shape = 1;
        track::join(t, c, b, 0);
    }
    const auto built = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
    check(built.ok() && built.issues.empty(), "built with no issues");
    check(built.stats.own_shapes == 1 && built.sections_text.find("TrackShapes ( 9") != std::string::npos, "the own piece a shape of the route's own");
    const auto all = with_own(l, built);
    const formats::TrackNode* junction = nullptr;
    for (const auto& node : built.database.nodes)
        if (node.kind == formats::TrackNodeKind::junction) junction = &node;
    const auto* shape = junction ? all.shape(junction->junction_shape) : nullptr;
    check(junction && junction->junction_shape == 8 && shape && shape->main_route == 1u && shape->paths.size() == 2
              && shape->file_name == "R65_1_11.trackpiece.json5",
          "its junction's shape: past the library's, its main route, its paths");
    if (shape)
        for (const auto& path : shape->paths)
            for (const auto n : path.sections) check(all.section(n) != nullptr, "its paths' sections in the library");
    simulation::TrackNetwork network(built.database, all);
    check(network.issues().empty(), "the network has no issues");
    if (junction) {
        const auto* state = network.junction(junction->index);
        check(state && state->main_route == 1u, "the junction set to its main route");
    }
    // The spans: each object on its node.
    std::set<scene::ObjectId> spanned;
    for (const auto& span : built.spans) spanned.insert(span.object);
    check(spanned.size() == 4 && spanned.contains(t.id()), "every object found by its node");
    // Drawn as its paths: two curves, the straights as their models (none).
    track::TrackPlacer placer;
    const auto placed = placer.place(s, pieces);
    std::size_t curves = 0;
    for (const auto& [tile, list] : placed.tiles)
        for (const auto& p : list)
            if (p.part.object == t.id() && p.placement.track_curve && p.placement.track_curve->samples.size() > 10) ++curves;
    check(curves == 2, "the own turnout drawn as its two paths");

    // Mirrored: its heels the other way, the same pointer each time.
    {
        track::TrackPiece left;
        left.piece.path = "Track/R65_1_11.trackpiece.json5";
        left.mirrored = true;
        const auto mirrored = pieces(left);
        const auto plain = pieces(*t.get<track::TrackPiece>());
        check(mirrored && plain && mirrored == pieces(left) && mirrored->connectors.size() == 3
                  && std::abs(mirrored->connectors[2].position.x + plain->connectors[2].position.x) < 1e-6
                  && std::abs(mirrored->connectors[2].heading + plain->connectors[2].heading) < 1e-6,
              "a mirrored piece: its diverging heel the other way");
    }
    // The own shapes' numbers kept: a mirrored straight (its key "shape 1
    // mirrored" sorted first) gets a new number, the turnout keeps 8.
    s.roots().back()->get<track::TrackPiece>()->mirrored = true;
    const auto again = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = built.ids});
    check(again.ok() && again.stats.own_shapes == 2 && again.ids.shapes.at("track/r65_1_11.trackpiece.json5") == 8
              && again.ids.shapes.at("shape 1 mirrored") == 9 && again.ids.next_shape == 10,
          "own shapes keep their numbers, a new one after them");
    const auto fresh = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
    check(fresh.ok() && fresh.ids.shapes.at("shape 1 mirrored") == 8, "(without the numbers the mirrored straight would take 8)");
    const auto saved = track::load_track_ids(track::save_track_ids(again.ids), error);
    check(saved && *saved == again.ids, "the shapes' numbers saved and read back: " + error);
}


// A turnout made by its parameters (stage 5, part 5): its geometry (the
// frog where the rails cross, the clearance where the axes are 4.1 m
// apart), its file with the parameters, the left one mirrored, a curve
// past the frog refused; laid and built as an own piece.
void turnouts() {
    track::TurnoutParameters p;
    p.name = "1/11";
    std::string error;
    const auto g = track::turnout_design(p, error);
    const double a = std::atan(1.0 / 11.0);
    check(error.empty() && std::abs(g.angle - a) < 1e-12 && g.insert > 0.0 && std::abs(g.curve - 300.0 * a) < 1e-9, "1/11, R 300: made: " + error);
    const auto piece = track::turnout_piece(p, error);
    check(error.empty() && piece.connectors.size() == 3 && piece.paths.size() == 2 && piece.main_route == 0u && std::abs(piece.gauge - 1.52f) < 1e-6,
          "its piece: three connectors, two paths, the straight the main route");
    if (piece.paths.size() != 2 || piece.connectors.size() != 3) return;
    const auto& diverging = piece.paths[1];
    check(std::abs(track::path_length(piece.paths[0]) - g.length) < 1e-4 && std::abs(track::path_length(diverging) - g.diverging) < 1e-3
              && std::abs(piece.connectors[1].position.z - g.length) < 1e-4,
          "the routes' lengths");
    // At the frog's centre the diverging track's left rail is on the
    // straight's right rail.
    const auto at_frog = track::path_pose(diverging, p.front + g.curve + g.insert);
    const glm::dvec2 left_rail = at_frog.position - track::right(at_frog.heading) * (p.gauge / 2.0);
    check(std::abs(left_rail.x - p.gauge / 2.0) < 1e-4 && std::abs(at_frog.heading - a) < 1e-6
              && std::abs(left_rail.y - (p.front + g.theoretical)) < 1e-4,
          "the rails cross at the frog's centre");
    const auto end = track::path_pose(diverging, track::path_length(diverging));
    check(std::abs(end.position.x - piece.connectors[2].position.x) < 1e-3 && std::abs(end.position.y - piece.connectors[2].position.z) < 1e-3
              && std::abs(piece.connectors[2].heading - a * 180.0 / std::numbers::pi) < 1e-3 && std::abs(g.offset - end.position.x) < 1e-3,
          "the diverging heel at its path's end, at the frog's angle");
    // The clearance: the diverging axis, run on straight, 4.1 m off.
    const double run_on = (g.clearance - end.position.y) / std::cos(a);
    check(std::abs(end.position.x + run_on * std::sin(a) - 4.1) < 1e-3 && std::abs(piece.clearance - g.clearance) < 1e-3 && g.clearance > g.length,
          "the clearance where the axes are 4.1 m apart");
    // Left: the mirror image.
    auto lp = p;
    lp.left = true;
    const auto left = track::turnout_piece(lp, error);
    check(error.empty() && left.connectors.size() == 3 && std::abs(left.connectors[2].position.x + piece.connectors[2].position.x) < 1e-6
              && std::abs(left.connectors[2].heading + piece.connectors[2].heading) < 1e-6 && track::turnout_file_stem(lp) == "turnout_1-11_R300_left",
          "a left one: the mirror image");
    // Its file: the piece and its parameters read back.
    const auto text = track::save_turnout_piece(piece, p);
    const auto loaded = track::load_piece(text);
    const auto back = track::turnout_parameters(text);
    check(loaded.ok() && loaded.issues.empty() && loaded.piece == piece && back && *back == p, "its file read back, the piece and its parameters");
    check(!track::turnout_parameters(track::save_piece(piece)), "a plain piece's file: no parameters");
    // A curve too large for the frog, a mark out of range: refused.
    auto wide = p;
    wide.radius = 3000.0;
    (void)track::turnout_design(wide, error);
    check(error.find("runs past the frog") != std::string::npos, "a curve past the frog refused: " + error);
    auto blunt = p;
    blunt.mark = 1.0;
    (void)track::turnout_piece(blunt, error);
    check(!error.empty(), "a mark of 1/1 refused");
    // Laid as an own piece between straights and built: a junction of the
    // route's own shape, its main route the straight.
    const auto l = library();
    auto own = std::make_shared<track::OwnPieces>();
    own->emplace(track::piece_key("Track/turnout_1-11_R300_right.trackpiece.json5"), std::make_shared<const track::TrackPieceDefinition>(loaded.piece));
    const auto shared = std::make_shared<const formats::TrackSectionLibrary>(l);
    const auto pieces = track::library_piece_source(shared, own);
    scene::Scene s;
    auto& before = s.create("before");
    before.add<track::TrackPiece>().msts_shape = 1;
    auto& t = s.create("made turnout");
    t.transform().position = {0.0, 0.0, 10.0};
    t.add<track::TrackPiece>().piece.path = "Track/turnout_1-11_R300_right.trackpiece.json5";
    track::join(before, 1, t, 0);
    const auto heels = track::piece_connectors(*pieces(*t.get<track::TrackPiece>()), t.transform());
    check(heels.size() == 3, "the made turnout's connectors in the scene");
    if (heels.size() != 3) return;
    for (std::uint32_t c = 1; c <= 2; ++c) {
        auto& b = s.create(c == 1 ? "straight on" : "diverging on");
        b.transform().position = heels[c].position;
        b.transform().rotation = glm::angleAxis(static_cast<float>(heels[c].heading), up);
        b.add<track::TrackPiece>().msts_shape = 1;
        track::join(t, c, b, 0);
    }
    const auto built = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
    check(built.ok() && built.issues.empty() && built.stats.own_shapes == 1, "built with no issues, the turnout a shape of the route's own");
    const auto all = with_own(l, built);
    const formats::TrackNode* junction = nullptr;
    for (const auto& node : built.database.nodes)
        if (node.kind == formats::TrackNodeKind::junction) junction = &node;
    const auto* shape = junction ? all.shape(junction->junction_shape) : nullptr;
    check(shape && shape->main_route == 0u && shape->paths.size() == 2 && std::abs(shape->clearance_distance - g.clearance) < 1e-2,
          "its junction: the straight its main route, its clearance");
    simulation::TrackNetwork network(built.database, all);
    check(network.issues().empty(), "the network has no issues");
    // Thrown by hand: this one by its object's word, a shape of its own
    // (its model the piece's); a piece that says so by its own.
    check(shape && !shape->manual_junction, "not thrown by hand");
    const auto hand_shape = [&](const char* what, const track::BuiltTrack& made) -> std::optional<formats::TrackShapeDefinition> {
        check(made.ok() && made.issues.empty(), std::string(what) + ": built with no issues");
        const auto own_shapes = with_own(l, made);
        for (const auto& node : made.database.nodes)
            if (node.kind == formats::TrackNodeKind::junction)
                if (const auto* s = own_shapes.shape(node.junction_shape)) return *s;
        return std::nullopt;
    };
    t.get<track::TrackPiece>()->by_hand = true;
    const auto by_object = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = built.ids});
    const auto one = hand_shape("a laid turnout thrown by hand", by_object);
    check(one && shape && one->manual_junction && one->file_name == shape->file_name && one->main_route == 0u && one->paths.size() == 2,
          "its junction's shape says so, the rest as it was");
    check(by_object.ids.shapes.size() == 1 && by_object.ids.shapes.begin()->first.ends_with(" by hand"), "its shape's own key");
    t.get<track::TrackPiece>()->by_hand = false;
    auto hand_piece = loaded.piece;
    hand_piece.by_hand = true;
    const auto hand_file = track::load_piece(track::save_piece(hand_piece));
    check(hand_file.ok() && hand_file.piece == hand_piece, "an own piece's file keeps it");
    auto hand_own = std::make_shared<track::OwnPieces>();
    hand_own->emplace(track::piece_key("Track/turnout_1-11_R300_right.trackpiece.json5"), std::make_shared<const track::TrackPieceDefinition>(hand_piece));
    const auto two = hand_shape("an own piece thrown by hand",
                                track::build_track({.scene = &s, .pieces = track::library_piece_source(shared, hand_own), .sections = &l}));
    check(two && two->manual_junction, "its junction's shape says so");
    // tsection.dat's: a shape's ManualJunctionShape in its piece; an
    // ordinary shape laid as a hand one.
    auto manual = *l.shape(7);
    check(!track::piece_from_msts(manual, l, error).by_hand, "a plain shape's piece is not");
    manual.manual_junction = true;
    check(track::piece_from_msts(manual, l, error).by_hand, "a ManualJunctionShape's is");
    scene::Scene laid;
    auto& plain = laid.create("library turnout");
    plain.add<track::TrackPiece>().msts_shape = 7;
    plain.get<track::TrackPiece>()->by_hand = true;
    auto& bit = laid.create("straight");
    bit.transform().position = {0.0, 0.0, -10.0};
    bit.add<track::TrackPiece>().msts_shape = 1;
    track::join(bit, 1, plain, 0);
    const auto three = hand_shape("a library turnout thrown by hand", track::build_track({.scene = &laid, .pieces = pieces, .sections = &l}));
    check(three && three->manual_junction && three->file_name == "turnout.s" && three->index != 7 && three->main_route == 0u, "a shape of the route's own of it");
}

// A node's pose `offset` metres along it (the game's evaluation).
simulation::TrackPoint node_pose(const formats::TrackNode& node, const formats::TrackSectionLibrary& l, double offset) {
    for (const auto& v : node.sections) {
        const auto* d = l.section(v.section);
        if (!d) break;
        if (offset <= d->length || &v == &node.sections.back()) return simulation::evaluate_section(v, *d, std::clamp(offset, 0.0, static_cast<double>(d->length)));
        offset -= d->length;
    }
    return {};
}

glm::dvec3 route_of(const simulation::TrackPoint& p) { return {p.tile_x * 2048.0 + p.x, p.y, p.tile_z * 2048.0 + p.z}; }

// The node an item is on, by the built nodes' item lists.
const formats::TrackNode* node_of_item(const formats::TrackDatabase& db, const std::uint32_t id) {
    for (const auto& n : db.nodes)
        if (n.kind == formats::TrackNodeKind::vector && std::find(n.items.begin(), n.items.end(), id) != n.items.end()) return &n;
    return nullptr;
}

// The objects on the track (stage 5): signals attached to an alignment, a
// piece laid the other way and a branch, built into SignalItems where
// their attachments put them, facing their way; numbers given and kept,
// shared by a copy at one place, new for a copy moved; a head whose track
// is gone off the track; an owned kind's item no head names dropped.
void signals() {
    const auto l = library();
    const auto shared = std::make_shared<const formats::TrackSectionLibrary>(l);
    const auto pieces = track::msts_piece_source(shared);
    Laid laid;
    lay(laid, pieces);
    auto& s = laid.scene;
    const auto signal = [&](const char* name, const scene::Object& on, const double distance, const bool reversed,
                            std::vector<track::SignalHead> heads) -> scene::Object& {
        auto& o = s.create(name);
        o.add<scene::Model>().file.path = "GLOBAL/SHAPES/signal.s";
        auto& a = o.add<track::TrackAttachment>();
        a.track = reflect::ObjectRef{on.id()};
        a.distance = distance;
        a.reversed = reversed;
        a.sideways = 2.5;
        a.turn = 180.0;
        o.add<track::TrackSignal>().heads = std::move(heads);
        const auto place = track::attached_place(s, a, pieces);
        if (place) {
            o.transform().position = place->position;
            o.transform().rotation = glm::quat(place->rotation);
        }
        return o;
    };
    auto& a = signal("A", *laid.line, 100.0, false, {{.sub_object = 0, .type = "T1"}, {.sub_object = 1, .type = "T2", .backward = true}});
    auto& b = signal("B", *laid.s2, 4.0, false, {{.sub_object = 0, .type = "T3"}});
    auto& c = signal("C", *laid.diverging, 30.0, true, {{.sub_object = 0, .type = "T4", .offset = 5.0}});
    // Its place: the attachment's offsets back from where it stands.
    {
        const auto line = track::track_path(*laid.line, 0, pieces);
        check(line && line->length > 300.0, "the line's path");
        track::TrackAttachment again;
        again.distance = a.get<track::TrackAttachment>()->distance;
        track::attach_offsets(again, line->pose(again.distance), a.transform().position, glm::dquat(a.transform().rotation));
        check(std::abs(again.sideways - 2.5) < 1e-6 && again.side == track::TrackSide::right && std::abs(std::abs(again.turn) - 180.0) < 1e-3
                  && std::abs(again.ahead) < 1e-6 && std::abs(again.height) < 1e-6,
              "an attachment's offsets worked out back from its place");
        const auto near = track::nearest_track_place(s, pieces, a.transform().position, 5.0);
        check(near && near->track == laid.line->id() && std::abs(near->distance - 100.0) < 0.01 && std::abs(near->aside - 2.5) < 0.01,
              "the nearest place on the track: the line at 100 m, 2.5 m aside");
    }
    auto built = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
    check(built.ok() && built.issues.empty(), "built with signals, no issues");
    const auto lib = with_own(l, built);
    const auto& db = built.database;
    const auto number = [&](const scene::Object& o, const std::uint32_t sub) {
        const auto it = built.item_numbers.find({o.id(), sub});
        return it == built.item_numbers.end() ? 0xFFFFFFFFu : it->second;
    };
    check(built.item_numbers.size() == 4 && db.items.size() == 4 && built.stats.scene_items_new == 4 && built.ids.items.size() == 4 && built.ids.next_item == 4,
          "four heads, four new items numbered from 0");
    // Each item: on a node, where its attachment puts it, its way.
    const auto item_check = [&](const scene::Object& o, const track::SignalHead& head, const char* what) {
        const auto id = number(o, head.sub_object);
        if (id >= db.items.size()) return check(false, std::string(what) + ": numbered");
        const auto& item = db.items[id];
        const auto* node = node_of_item(db, id);
        const auto place = track::attached_place(s, *o.get<track::TrackAttachment>(), pieces, head.offset);
        check(item.kind == formats::TrackItemKind::signal && item.name == head.type && node && place, std::string(what) + ": a signal item on a node");
        if (!node || !place) return;
        const auto p = node_pose(*node, lib, item.distance);
        const auto there = route_of(p);
        check(glm::length(glm::dvec2(there.x - place->track.position.x, there.z - place->track.position.z)) < 0.01,
              std::string(what) + ": where its attachment puts it");
        // Its way: the node's heading there, or against it.
        const double node_heading = p.heading + (item.signal_direction ? pi : 0.0);
        const double facing = place->track.heading + (head.backward ? pi : 0.0);
        check(std::cos(node_heading - facing) > 0.99, std::string(what) + ": facing the trains it governs");
        const glm::dvec3 rdata{item.rdata_tile[0] * 2048.0 + item.rdata[0], item.rdata[1], item.rdata_tile[1] * 2048.0 + item.rdata[2]};
        check(item.has_rdata && glm::length(rdata - there) < 0.01, std::string(what) + ": its RData there");
    };
    item_check(a, a.get<track::TrackSignal>()->heads[0], "A's head");
    item_check(a, a.get<track::TrackSignal>()->heads[1], "A's other-way head");
    item_check(b, b.get<track::TrackSignal>()->heads[0], "B on a piece laid the other way");
    item_check(c, c.get<track::TrackSignal>()->heads[0], "C reversed, 5 m on");
    // Sorted along their nodes.
    for (const auto& n : db.nodes)
        for (std::size_t i = 1; i < n.items.size(); ++i) check(db.items[n.items[i - 1]].distance <= db.items[n.items[i]].distance, "items along the node");
    // The game's placement: a world Signal naming its items once numbered.
    {
        track::TrackPlacer placer;
        const auto placed = placer.place(s, pieces);
        std::size_t found = 0;
        for (const auto& [_, list] : placed.tiles)
            for (const auto& p : list)
                if (p.placement.kind == formats::WorldObjectKind::signal) {
                    ++found;
                    check(p.placement.shape_file == std::filesystem::path("GLOBAL/SHAPES/signal.s") && !p.placement.signal_units.empty()
                              && p.placement.signal_units[0].track_item == 0xFFFFFFFFu,
                          "a signal placed, its unnumbered heads naming no item");
                }
        check(found == 3, "three signals placed");
    }
    check(track::number_track_items(s, built) == 4 && a.get<track::TrackSignal>()->heads[1].item == number(a, 1), "the numbers into the scene's heads");
    // Built again: the same database.
    const auto text = formats::write_track_database(db);
    const auto again = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = built.ids});
    check(formats::write_track_database(again.database) == text && again.item_numbers == built.item_numbers && again.stats.scene_items_new == 0,
          "built again: the same items, no new numbers");
    // A copy where A stands: its items shared; moved on, new ones.
    auto& copy = signal("A copy", *laid.line, 100.0, false, a.get<track::TrackSignal>()->heads);
    auto shared_build = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = again.ids});
    check(shared_build.stats.scene_items_new == 0 && shared_build.database.items.size() == 4 && number(copy, 0) == 0xFFFFFFFFu
              && shared_build.item_numbers.at({copy.id(), 0}) == built.item_numbers.at({a.id(), 0}),
          "a copy at the same place shares the items");
    copy.get<track::TrackAttachment>()->distance = 150.0;
    auto moved = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = again.ids});
    check(moved.stats.scene_items_new == 2 && moved.database.items.size() == 6 && moved.item_numbers.at({copy.id(), 0}) >= 4, "a copy moved: new items");
    const auto moved_again = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = moved.ids});
    check(moved_again.item_numbers == moved.item_numbers, "the new numbers kept by the ids");
    std::string error;
    const auto saved = track::load_track_ids(track::save_track_ids(moved.ids), error);
    check(saved && *saved == moved.ids, "the items' numbers saved and read back: " + error);
    s.destroy(copy);
    // The heads' ways: their links (TrSignalDirs) worked out by the build.
    // A faces the turnout and is for its diverging path; B trails it out of
    // the straight one, C out of the diverging one.
    {
        auto& a_heads = a.get<track::TrackSignal>()->heads;
        a_heads[0].route = reflect::ObjectRef{laid.turnout->id()};
        a_heads[0].route_path = 1;
        auto& b_head = b.get<track::TrackSignal>()->heads[0];
        b_head.route = reflect::ObjectRef{laid.turnout->id()};
        b_head.route_path = 0;
        auto& c_head = c.get<track::TrackSignal>()->heads[0];
        c_head.route = reflect::ObjectRef{laid.turnout->id()};
        c_head.route_path = 1;
        const auto linked = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = again.ids});
        const auto& ldb = linked.database;
        const auto node_of_object = [&](const scene::Object& o) {
            for (const auto& span : linked.spans)
                if (span.object == o.id() && span.end > span.start) return span.node;
            return 0u;
        };
        std::uint32_t junction = 0;
        for (const auto& n : ldb.nodes)
            if (n.kind == formats::TrackNodeKind::junction) junction = n.index;
        const auto branch = [&](const scene::Object& o) {
            const auto& pins = ldb.nodes[junction].pins;
            for (std::uint32_t k = 1; k < pins.size(); ++k)
                if (pins[k].node == node_of_object(o)) return k - 1;
            return 99u;
        };
        const auto link_of = [&](const scene::Object& o, const std::uint32_t sub) -> std::optional<formats::TrackSignalDirection> {
            const auto id = linked.item_numbers.at({o.id(), sub});
            const auto& dirs = ldb.items[id].signal_directions;
            if (dirs.size() != 1) return std::nullopt;
            return dirs[0];
        };
        const auto is = [&](const std::optional<formats::TrackSignalDirection>& d, const std::uint32_t b) {
            return d && d->junction == junction && d->values[0] == 1 && d->values[1] == b && d->values[2] == 0;
        };
        check(junction != 0 && branch(*laid.diverging) < 2 && branch(*laid.s1) < 2 && branch(*laid.diverging) != branch(*laid.s1),
              "the turnout's junction and its two branches");
        check(linked.ok() && linked.issues.empty() && linked.stats.head_links == 3, "three heads' links worked out");
        check(is(link_of(a, 0), branch(*laid.diverging)), "A faces the switch: its link the diverging branch");
        check(is(link_of(b, 0), branch(*laid.s1)), "B trails it out of the straight branch: its link that branch");
        check(is(link_of(c, 0), branch(*laid.diverging)), "C trails it out of the diverging branch: its link that branch");
        check(link_of(a, 1) == std::nullopt, "A's other-way head: no way, no link");
        // Left where the database has them: their links as the scene has
        // them (a converted route's, RTS's) kept, and checked; none there,
        // the way's.
        const auto linked_lib = with_own(l, linked);
        {
            const auto none = track::build_track({.scene = &s, .pieces = pieces, .sections = &linked_lib, .original = &ldb, .ids = linked.ids});
            const auto& d = none.database.items[none.item_numbers.at({b.id(), 0})].signal_directions;
            check(none.stats.head_links_kept == 3 && d.size() == 1 && d[0].junction == junction && d[0].values[1] == branch(*laid.s1),
                  "left in place with no links in the scene: the way's written");
        }
        for (auto* o : {&a, &b, &c})
            for (auto& head : o->get<track::TrackSignal>()->heads)
                if (const auto d = link_of(*o, head.sub_object)) head.links = {{d->junction, {d->values[0], d->values[1], d->values[2]}}};
        const auto kept = track::build_track({.scene = &s, .pieces = pieces, .sections = &linked_lib, .original = &ldb, .ids = linked.ids});
        check(kept.stats.head_links == 0 && kept.stats.head_links_kept == 3 && kept.stats.head_links_kept_same == 3,
              "built over their own database: links kept, each the one the way gives (" + std::to_string(kept.stats.head_links) + ", "
                  + std::to_string(kept.stats.head_links_kept) + ", " + std::to_string(kept.stats.head_links_kept_same) + ")");
        // A head whose way is not ahead of it: an issue, its links as they were.
        a_heads[1].route = reflect::ObjectRef{laid.turnout->id()};
        a_heads[1].route_path = 0;
        a_heads[1].links = {{.junction = 77, .values = {1, 0, 0}}};
        const auto behind = track::build_track({.scene = &s, .pieces = pieces, .sections = &l, .ids = again.ids});
        const auto lost = std::find_if(behind.issues.begin(), behind.issues.end(),
                                       [](const track::TrackBuildIssue& i) { return i.kind == track::TrackBuildIssueKind::head_way_not_found; });
        const auto& lost_dirs = behind.database.items[behind.item_numbers.at({a.id(), 1})].signal_directions;
        check(behind.stats.head_ways_lost == 1 && lost != behind.issues.end() && lost_dirs.size() == 1 && lost_dirs[0].junction == 77,
              "a way behind the head: an issue, its links left as they were");
        for (auto* head : {&a_heads[0], &a_heads[1], &b_head, &c_head}) {
            head->route = {};
            head->route_path = 0;
            head->links.clear();
        }
    }
    // On track that is gone: off it, an issue.
    {
        scene::Scene lone;
        auto& o = lone.create("lone");
        o.add<track::TrackAttachment>().track = reflect::ObjectRef{12345};
        o.add<track::TrackSignal>().heads = {{.sub_object = 0, .type = "T1"}};
        const auto off = track::build_track({.scene = &lone, .pieces = pieces, .sections = &l});
        check(off.ok() && off.stats.scene_items_off == 1 && off.issues.size() == 1 && off.issues[0].kind == track::TrackBuildIssueKind::item_off_track
                  && off.database.items.size() == 1,
              "a head on no track: its item left off it, an issue");
    }
    // As a converted route's: the database built first the original, C
    // deleted. The scene holding signals: C's item dropped; else carried.
    {
        const auto c_item = number(c, 0);
        s.destroy(c);
        const auto held = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = again.ids});
        check(held.stats.items_dropped == 0 && node_of_item(held.database, c_item), "not held by the scene: C's item carried from the TDB");
        s.create("Track items").add<track::TrackItemsOwned>().kinds = {"signal"};
        const auto owned = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = again.ids});
        check(owned.stats.items_dropped == 1 && !node_of_item(owned.database, c_item) && owned.database.items.size() == db.items.size()
                  && owned.stats.scene_items_same == 3,
              "held by the scene: C's item dropped from the track (kept in the table), the others where they were");
    }
}


// Speed posts (stage 5, part 3): a limit with an item on two tracks (each
// its own trains), a kilometre post; built into SpeedPostItems where their
// items are, the limit's angle for the trains its attachment faces; kept
// when built again, turned round with its post, dropped with its object
// where the scene holds the kind; numbers written into the scene.
void speed_posts() {
    const auto l = library();
    const auto shared = std::make_shared<const formats::TrackSectionLibrary>(l);
    const auto pieces = track::msts_piece_source(shared);
    Laid laid;
    lay(laid, pieces);
    auto& s = laid.scene;
    const auto post = [&](const char* name, const double distance, const bool reversed) -> scene::Object& {
        auto& o = s.create(name);
        o.add<scene::Model>().file.path = "GLOBAL/SHAPES/post.s";
        auto& a = o.add<track::TrackAttachment>();
        a.track = reflect::ObjectRef{laid.line->id()};
        a.distance = distance;
        a.reversed = reversed;
        a.sideways = 3.0;
        o.add<track::TrackSpeedPost>();
        if (const auto place = track::attached_place(s, a, pieces)) {
            o.transform().position = place->position;
            o.transform().rotation = glm::quat(place->rotation);
        }
        return o;
    };
    auto& limit = post("limit", 50.0, false);
    {
        auto& p = *limit.get<track::TrackSpeedPost>();
        p.flags = track::speed_post_flags(0, track::SpeedPostKind::limit);
        p.speed = 60.0f;
        p.items = {{.track = reflect::ObjectRef{laid.line->id()}, .path = 0, .distance = 50.0, .trains = 0x20},
                   {.track = reflect::ObjectRef{laid.diverging->id()}, .path = 0, .distance = 10.0, .trains = 0x80}};
    }
    auto& km = post("km", 120.0, false);
    {
        auto& p = *km.get<track::TrackSpeedPost>();
        p.flags = 0;
        p.number = 1371.5f;
        p.items = {{.track = reflect::ObjectRef{laid.line->id()}, .path = 0, .distance = 120.0}};
    }
    check(track::speed_post_kind(limit.get<track::TrackSpeedPost>()->flags) == track::SpeedPostKind::limit
              && track::speed_post_kind(3) == track::SpeedPostKind::end && track::speed_post_kind(1) == track::SpeedPostKind::warning
              && track::speed_post_kind(0x80) == track::SpeedPostKind::post,
          "speed posts' kinds by their flags");
    auto built = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
    check(built.ok() && built.issues.empty() && built.item_numbers.size() == 3 && built.stats.scene_items_new == 3, "built with speed posts: three items");
    const auto lib = with_own(l, built);
    const auto& db = built.database;
    const auto number = [&](const scene::Object& o, const std::uint32_t k) {
        const auto it = built.item_numbers.find({o.id(), k});
        return it == built.item_numbers.end() ? 0xFFFFFFFFu : it->second;
    };
    const auto line_path = track::track_path(*laid.line, 0, pieces);
    const double travel = line_path ? line_path->pose(50.0).heading : 0.0;
    // Each item: on its node where its place is, saying what the post says.
    const auto item_check = [&](const scene::Object& o, const std::uint32_t k, const char* what) -> const formats::TrackItem* {
        const auto id = number(o, k);
        if (id >= db.items.size()) {
            check(false, std::string(what) + ": numbered");
            return nullptr;
        }
        const auto& item = db.items[id];
        const auto* node = node_of_item(db, id);
        const auto& spi = o.get<track::TrackSpeedPost>()->items[k];
        const auto* on = s.find(spi.track.id);
        const auto path = on ? track::track_path(*on, spi.path, pieces) : std::nullopt;
        check(item.kind == formats::TrackItemKind::speed_post && item.keyword == "SpeedPostItem" && node && path, std::string(what) + ": a speed post item on a node");
        if (!node || !path) return &item;
        const auto at = route_of(node_pose(*node, lib, item.distance));
        const auto want = path->pose(spi.distance).position;
        check(glm::length(glm::dvec2(at.x - want.x, at.z - want.z)) < 0.01, std::string(what) + ": where its place on its track is");
        const glm::dvec3 rdata{item.rdata_tile[0] * 2048.0 + item.rdata[0], item.rdata[1], item.rdata_tile[1] * 2048.0 + item.rdata[2]};
        check(item.has_rdata && item.has_pdata && glm::length(rdata - want) < 0.01, std::string(what) + ": its RData and PData there");
        return &item;
    };
    const auto* l0 = item_check(limit, 0, "the limit's first item");
    const auto* l1 = item_check(limit, 1, "the limit's item on the branch");
    const auto* k0 = item_check(km, 0, "the kilometre post's item");
    if (l0 && l1 && k0) {
        const auto p0 = formats::speed_post(*l0), p1 = formats::speed_post(*l1), pk = formats::speed_post(*k0);
        check(p0 && p0->limit && !p0->resume && std::abs(p0->speed * 3.6f - 60.0f) < 0.01f && p0->passenger && !p0->freight,
              "the limit's first item: 60 km/h for passenger trains");
        check(p1 && p1->limit && p1->passenger && p1->freight, "its item on the branch: for all trains");
        check(l0->speed_post_data.size() == 3 && l0->speed_post_data[0] == 34.0f && l0->speed_post_data[1] == 60.0f,
              "its values in RTS's order: flags, speed, angle");
        check(p0 && std::cos(track::speed_post_travel(p0->angle) - travel) > 0.999, "its angle for the trains its attachment faces");
        check(pk && !pk->limit && !pk->warning && pk->number == 1371.5f, "the kilometre post: its number");
    }
    // Built again over its own database: kept where they were.
    auto& owner = s.create("Track items");
    owner.add<track::TrackItemsOwned>().kinds = {formats::to_string(formats::TrackItemKind::speed_post)};
    for (auto* o : {&limit, &km})
        for (std::uint32_t k = 0; k < o->get<track::TrackSpeedPost>()->items.size(); ++k) o->get<track::TrackSpeedPost>()->items[k].item = number(*o, k);
    const auto again = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = built.ids});
    {
        const auto x = formats::write_track_database(again.database), y = formats::write_track_database(db);
        std::size_t at = 0;
        while (at < x.size() && at < y.size() && x[at] == y[at]) ++at;
        check(again.ok() && again.stats.scene_items_same == 3 && again.stats.scene_items_new == 0 && x == y,
              "built again over its own database: the same database (" + std::to_string(again.stats.scene_items_same) + " the same; "
                  + (x == y ? std::string() : y.substr(at > 80 ? at - 80 : 0, 160) + " | " + x.substr(at > 80 ? at - 80 : 0, 160)) + ")");
    }
    // Turned round: the limit's angle the other way.
    limit.get<track::TrackAttachment>()->reversed = true;
    const auto turned = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = built.ids});
    const auto t0 = formats::speed_post(turned.database.items[number(limit, 0)]);
    check(t0 && std::cos(track::speed_post_travel(t0->angle) - travel) < -0.999, "turned round: its angle for the trains the other way");
    limit.get<track::TrackAttachment>()->reversed = false;
    // Its object deleted: its item off the track (the scene holds the kind).
    s.destroy(km);
    const auto without = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = built.ids});
    check(without.stats.items_dropped == 1 && node_of_item(without.database, number(limit, 0)) != nullptr,
          "the kilometre post deleted: its item dropped, the limit's kept");
    // The numbers into the scene.
    limit.get<track::TrackSpeedPost>()->items[0].item.reset();
    check(track::number_track_items(s, built) == 1 && limit.get<track::TrackSpeedPost>()->items[0].item == number(limit, 0),
          "the build's numbers written into the scene's items");
    // The game's placement: a Speedpost naming its items.
    track::TrackPlacer placer;
    std::size_t placed = 0;
    for (const auto& [_, list] : placer.place(s, pieces).tiles)
        for (const auto& p : list)
            if (p.placement.kind == formats::WorldObjectKind::speed_post)
                placed += p.placement.rail_items.size() == 2 && p.placement.rail_items[0] == number(limit, 0);
    check(placed == 1, "placed as a world Speedpost naming its items");
}

// Kilometre posts made along the track (stage 5, part 3): from a generator
// on the line every 100 m a picket, every 200 m a post, across the turnout
// the straight way and onto the piece laid backwards, to where the track
// ends; each where its chainage puts it, a post a speed post with its
// number; the walk the other way back to the start.
void chainage() {
    const auto l = library();
    const auto shared = std::make_shared<const formats::TrackSectionLibrary>(l);
    const auto pieces = track::msts_piece_source(shared);
    Laid laid;
    lay(laid, pieces);
    auto& s = laid.scene;
    const auto line = track::track_path(*laid.line, 0, pieces);
    check(line.has_value(), "the line's path");
    if (!line) return;
    // The walk: along the line, the turnout's straight path, the straight,
    // the piece laid backwards (against its path), then the end.
    {
        const auto w = track::walk_track(s, pieces, {laid.line->id(), 0, 0.0}, false, line->length + 15.0);
        check(w.spot.track == laid.s1->id() && std::abs(w.spot.distance - 5.0) < 1e-6 && !w.reversed && std::abs(w.walked - (line->length + 15.0)) < 1e-6,
              "walked across the turnout the straight way onto the straight");
        const auto far = track::walk_track(s, pieces, {laid.line->id(), 0, 0.0}, false, line->length + 25.0);
        check(far.spot.track == laid.s2->id() && far.reversed && std::abs(far.spot.distance - 5.0) < 1e-6, "onto the piece laid backwards, against its path");
        const auto end = track::walk_track(s, pieces, {laid.line->id(), 0, 0.0}, false, line->length + 1000.0);
        check(end.spot.track == laid.s2->id() && std::abs(end.walked - (line->length + 30.0)) < 1e-6 && std::abs(end.spot.distance) < 1e-6,
              "to where the track ends");
        const auto back = track::walk_track(s, pieces, far.spot, !far.reversed, line->length + 25.0);
        check(back.spot.track == laid.line->id() && std::abs(back.spot.distance) < 1e-6, "walked back to the start");
    }
    // The tracks abreast: 2 m into the turnout, its other path there the
    // same track, the line's end short of it not abreast; at the
    // diverging heel the piece laid backwards beside it.
    {
        const auto index = track::index_track_paths(s, pieces);
        const auto t0 = track::track_path(*laid.turnout, 0, pieces);
        const auto near_toe = t0 ? track::tracks_abreast(index, {laid.turnout->id(), 0, t0->pose(2.0).position}, 6.0) : std::vector<track::TrackPlaceFound>{};
        check(t0 && near_toe.empty(), "2 m into the turnout: no other track abreast (" + std::to_string(near_toe.size()) + ")");
        const auto d = track::track_path(*laid.diverging, 0, pieces);
        const auto t1 = track::track_path(*laid.turnout, 1, pieces);
        const auto heel = t1 ? track::tracks_abreast(index, {laid.turnout->id(), 1, t1->pose(t1->length).position}, 6.0) : std::vector<track::TrackPlaceFound>{};
        bool straight = false;
        for (const auto& f : heel) straight = straight || f.track == laid.s2->id();
        check(d && straight, "at the diverging heel: the straight path abreast (" + std::to_string(heel.size()) + ")");
    }
    auto& g = s.create("chainage");
    auto& a = g.add<track::TrackAttachment>();
    a.track = reflect::ObjectRef{laid.line->id()};
    a.distance = 30.0;
    auto& c = g.add<track::TrackChainage>();
    c.start = 12.97;
    c.length = 5000.0;
    c.post_every = 200.0;
    c.picket_every = 100.0;
    c.post_model = "GLOBAL/SHAPES/kmpost.s";
    c.picket_model = "GLOBAL/SHAPES/picket.s";
    c.flags = 0x180;
    const auto marks = track::chainage_marks(g, pieces);
    const double total = line->length - 30.0 + 30.0;
    const std::size_t want = static_cast<std::size_t>(std::floor((12970.0 + total) / 100.0) - std::ceil(12970.0 / 100.0)) + 1;
    check(marks.size() == want && !marks.empty() && std::abs(marks.front().chainage - 13000.0) < 1e-6 && marks.front().post,
          "marks every 100 m from 13.000 km to where the track ends (" + std::to_string(marks.size()) + " of " + std::to_string(want) + ")");
    bool placed = true;
    for (const auto& m : marks) {
        if (m.at.spot.track == laid.line->id()) placed = placed && std::abs(m.at.spot.distance - (30.0 + m.chainage - 12970.0)) < 1e-6;
        placed = placed && m.post == (std::fmod(m.chainage + 1e-6, 200.0) < 1e-3);
    }
    check(placed, "each where its chainage puts it, a post every 200 m");
    // Made: a post's speed post and its number, a picket's model alone.
    std::size_t posts = 0, pickets = 0;
    for (const auto& m : marks) {
        auto& o = s.create(track::mark_name(m));
        track::make_mark(o, g, m, pieces);
        if (const auto* p = o.get<track::TrackSpeedPost>()) {
            ++posts;
            check(track::speed_post_kind(p->flags) == track::SpeedPostKind::post && std::abs(p->number - m.chainage / 1000.0) < 1e-3
                      && p->items.size() == 1 + m.abreast.size() && p->items[0].trains == 0x80 && (p->flags & 0x100) != 0,
                  "a post: " + o.name);
        } else {
            ++pickets;
        }
    }
    check(track::mark_name(marks.front()) == "km 13" && posts > 0 && pickets > 0 && track::generated_by(s, g.id()).size() == marks.size(),
          "the posts and pickets made, named, the generator's");
    // Numbered by the kilometre that begins there: one more.
    c.number = track::ChainageNumber::next_km;
    const auto next = track::chainage_marks(g, pieces);
    check(!next.empty() && next.front().post && std::abs(next.front().number - 14.0) < 1e-9 && track::mark_name(next.front()) == "km 14",
          "numbered by the next kilometre: km 14 at 13.000 km");
    c.number = track::ChainageNumber::at_post;
    auto built = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
    std::size_t items = 0;
    for (const auto& item : built.database.items)
        if (const auto p = formats::speed_post(item); p && !p->limit && !p->warning) ++items;
    check(built.ok() && items == posts, "built: a SpeedPostItem each post");
    track::TrackPlacer placer;
    std::size_t statics = 0;
    for (const auto& [_, list] : placer.place(s, pieces).tiles)
        for (const auto& p : list) statics += p.placement.kind == formats::WorldObjectKind::static_object && p.placement.shape_file.filename() == "picket.s";
    check(statics == pickets, "the pickets placed as the game's static objects");
    // Two-sided (the testers' kilometre posts): the post at 13.000 km shows
    // 13 to the trains running up the chainage, 14 to the others, each plate
    // by the way it faces; a numbered picket (its model's plates given) the
    // picket that ends on each side, with no item.
    {
        check(std::abs(marks.front().front - 13.0) < 1e-9 && std::abs(marks.front().back - 14.0) < 1e-9,
              "the post at 13.000 km: 13 on one side, 14 on the other");
        const auto first_picket = std::find_if(marks.begin(), marks.end(), [](const track::ChainageMark& m) { return !m.post; });
        check(first_picket != marks.end() && first_picket->front == 1.0 && first_picket->back == 2.0 && track::mark_name(*first_picket) == "PK 13+1",
              "the picket at 13.100 km: 1 on one side, 2 on the other");
        if (first_picket == marks.end()) return;
        // Pickets with no numbers (their model's plates not known): a note
        // in the Problems list; with plates none.
        const auto notes = [&] {
            std::size_t n = 0;
            for (const auto& issue : track::check_track(s, pieces, {}).issues)
                n += issue.kind == track::TrackIssueKind::track_objects && issue.objects.size() == 1 && issue.objects[0] == g.id()
                     && issue.arguments.size() == 2 && issue.arguments[1] == c.picket_model;
            return n;
        };
        check(notes() == 1 && track::track_issue_warning(track::TrackIssueKind::track_objects), "pickets with no numbers: a warning in the Problems list");
        c.plates = {{0.02f, 2.04f, 0.22f, 2.35619f}, {-0.04f, 2.04f, -0.17f, 0.785398f}};
        c.digit_texture = "digits.ace";
        c.picket_plates = c.plates;
        c.picket_digit_texture = "digits.ace";
        check(notes() == 0, "numbered pickets: no note");
        auto& post = s.create("two-sided post");
        track::make_mark(post, g, marks.front(), pieces);
        auto& picket = s.create("numbered picket");
        track::make_mark(picket, g, *first_picket, pieces);
        const auto* pp = picket.get<track::TrackSpeedPost>();
        check(pp && pp->items.empty() && pp->number == 1.0f && pp->front_number == 1.0f && pp->back_number == 2.0f,
              "a numbered picket: a post with no items, 1 and 2");
        const auto* kp = post.get<track::TrackSpeedPost>();
        check(kp && kp->number == 13.0f && kp->front_number == 13.0f && kp->back_number == 14.0f, "the post: its number 13, its sides 13 and 14");
        track::TrackPlacer two;
        std::vector<std::string> post_texts, picket_texts;
        for (const auto& [_, list] : two.place(s, pieces).tiles)
            for (const auto& p : list) {
                if (p.part.object == post.id()) post_texts = p.placement.speed_sign_texts;
                if (p.part.object == picket.id()) picket_texts = p.placement.speed_sign_texts;
            }
        check(post_texts == std::vector<std::string>{"14", "13"}, "placed: the plate facing the trains running up shows 13, the other 14");
        check(picket_texts == std::vector<std::string>{"2", "1"}, "the picket's plates: 1 and 2");
        const auto again = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
        std::size_t posts_again = 0;
        for (const auto& item : again.database.items)
            if (const auto p = formats::speed_post(item); p && !p->limit && !p->warning) ++posts_again;
        check(again.ok() && posts_again == posts + 1, "built: the numbered picket no item");
    }
}

// Platforms, sidings and level crossings (stage 5, part 4): a platform on
// the line from 20 m 60 m the way the line runs, a siding from 110 m 50 m
// back, a level crossing over the line and the diverging track; built into
// two linked PlatformItems and SidingItems (the first end's flags 0, the
// last's 0xFFFF0000) and a LevelCrItem on each track, where their places
// are; built again over its own database the same; longer than its node:
// its last end at the node's end and an issue; deleted: its items dropped;
// the crossing placed as the world's LevelCr naming its items, its items
// moved with it.
void spans() {
    const auto l = library();
    const auto shared = std::make_shared<const formats::TrackSectionLibrary>(l);
    const auto pieces = track::msts_piece_source(shared);
    Laid laid;
    lay(laid, pieces);
    auto& s = laid.scene;
    const auto on = [&](scene::Object& o, scene::Object& track, const double distance, const bool reversed) {
        auto& a = o.add<track::TrackAttachment>();
        a.track = reflect::ObjectRef{track.id()};
        a.distance = distance;
        a.reversed = reversed;
        track::follow_track(o, pieces);
        return &a;
    };
    auto& platform = s.create("platform");
    on(platform, *laid.line, 20.0, false);
    {
        auto& p = platform.add<track::TrackPlatform>();
        p.name = "Platform 1";
        p.station = "Station";
        p.length = 60.0;
        p.min_wait = 120;
        p.passengers = 15;
    }
    auto& siding = s.create("siding");
    on(siding, *laid.line, 110.0, true);
    {
        auto& sd = siding.add<track::TrackSiding>();
        sd.name = "Siding 3";
        sd.length = 50.0;
    }
    auto& crossing = s.create("crossing");
    crossing.add<scene::Model>().file.path = "GLOBAL/SHAPES/crossing.s";
    on(crossing, *laid.line, 100.0, false);
    {
        auto& c = crossing.add<track::TrackLevelCrossing>();
        c.items = {{.track = reflect::ObjectRef{laid.line->id()}, .distance = 100.0}, {.track = reflect::ObjectRef{laid.diverging->id()}, .distance = 10.0}};
        c.tracks = 2;
        c.parameters = {30.0f, 20.0f};
    }
    check(track::is_track_span_object(platform) && !track::is_track_item_object(platform) && track::is_track_item_object(crossing),
          "a platform: a span, no world object; a crossing: an object on the track the game places");
    auto built = track::build_track({.scene = &s, .pieces = pieces, .sections = &l});
    check(built.ok() && built.issues.empty() && built.item_numbers.size() == 6 && built.stats.scene_items_new == 6,
          "built: six items (" + std::to_string(built.item_numbers.size()) + ", " + std::to_string(built.stats.scene_items_new) + ")");
    const auto lib = with_own(l, built);
    const auto& db = built.database;
    const auto number = [&](const scene::Object& o, const std::uint32_t k) {
        const auto it = built.item_numbers.find({o.id(), k});
        return it == built.item_numbers.end() ? 0xFFFFFFFFu : it->second;
    };
    const auto line = track::track_path(*laid.line, 0, pieces);
    const auto diverging = track::track_path(*laid.diverging, 0, pieces);
    if (!line || !diverging) {
        check(false, "the paths");
        return;
    }
    // An item: its kind, on a node where the place on its track is.
    const auto item_at = [&](const std::uint32_t id, const formats::TrackItemKind kind, const glm::dvec3& want, const std::string& what) -> const formats::TrackItem* {
        if (id >= db.items.size()) {
            check(false, what + ": numbered");
            return nullptr;
        }
        const auto& item = db.items[id];
        const auto* node = node_of_item(db, id);
        check(item.kind == kind && node, what + ": on a node");
        if (!node) return &item;
        const auto at = route_of(node_pose(*node, lib, item.distance));
        check(glm::length(glm::dvec2(at.x - want.x, at.z - want.z)) < 0.01, what + ": where its place is");
        const glm::dvec3 rdata{item.rdata_tile[0] * 2048.0 + item.rdata[0], item.rdata[1], item.rdata_tile[1] * 2048.0 + item.rdata[2]};
        check(item.has_rdata && glm::length(rdata - want) < 0.01, what + ": its RData there");
        return &item;
    };
    const auto* p0 = item_at(number(platform, 0), formats::TrackItemKind::platform, line->pose(20.0).position, "the platform's first end");
    const auto* p1 = item_at(number(platform, 1), formats::TrackItemKind::platform, line->pose(80.0).position, "its last end");
    if (p0 && p1)
        check(p0->keyword == "PlatformItem" && p0->item_flags == 0 && p1->item_flags == 0xFFFF0000u && p0->linked == p1->id && p1->linked == p0->id
                  && p0->name == "Platform 1" && p1->station == "Station" && p0->min_wait == 120 && p1->passengers == 15 && !p0->has_pdata
                  && std::abs(std::abs(p1->distance - p0->distance) - 60.0f) < 0.01f,
              "the platform: two PlatformItems naming each other, flags 0 and 0xFFFF0000, its name, station, wait, passengers, 60 m apart");
    const auto* s0 = item_at(number(siding, 0), formats::TrackItemKind::siding, line->pose(110.0).position, "the siding's first end");
    const auto* s1 = item_at(number(siding, 1), formats::TrackItemKind::siding, line->pose(60.0).position, "its last end (back along the line)");
    if (s0 && s1)
        check(s0->keyword == "SidingItem" && s0->item_flags == 0 && s1->item_flags == 0xFFFF0000u && s0->linked == s1->id && s1->name == "Siding 3",
              "the siding: two SidingItems naming each other");
    const auto* c0 = item_at(number(crossing, 0), formats::TrackItemKind::level_crossing, line->pose(100.0).position, "the crossing's item on the line");
    const auto* c1 = item_at(number(crossing, 1), formats::TrackItemKind::level_crossing, diverging->pose(10.0).position, "its item on the branch");
    if (c0 && c1) check(c0->keyword == "LevelCrItem" && c0->data_flags == 6 && c0->has_pdata && c1->has_pdata, "the crossing's items: LevelCrItems with PData");
    // Built again over its own database: the same.
    auto& owner = s.create("Track items");
    owner.add<track::TrackItemsOwned>().kinds = {formats::to_string(formats::TrackItemKind::platform), formats::to_string(formats::TrackItemKind::siding),
                                                 formats::to_string(formats::TrackItemKind::level_crossing)};
    check(track::number_track_items(s, built) == 6 && platform.get<track::TrackPlatform>()->last_item == number(platform, 1)
              && crossing.get<track::TrackLevelCrossing>()->items[1].item == number(crossing, 1),
          "the build's numbers written into the platform, the siding and the crossing");
    const auto again = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = built.ids});
    check(again.ok() && again.stats.scene_items_same == 6 && formats::write_track_database(again.database) == formats::write_track_database(db),
          "built again over its own database: the same database");
    // Longer than its node: its last end at the node's end.
    platform.get<track::TrackPlatform>()->length = 5000.0;
    const auto longer = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = built.ids});
    const auto* far = longer.database.items.size() > number(platform, 1) ? &longer.database.items[number(platform, 1)] : nullptr;
    check(longer.issues.size() == 1 && longer.issues[0].kind == track::TrackBuildIssueKind::span_past_node && far
              && std::abs(far->distance - static_cast<float>(line->length)) < 0.05f,
          "5 km long: its last end at its node's end, an issue");
    platform.get<track::TrackPlatform>()->length = 60.0;
    // The crossing moved 5 m along: its items with it.
    {
        auto& a = *crossing.get<track::TrackAttachment>();
        const auto before = track::spot_of(a);
        a.distance += 5.0;
        track::follow_track(crossing, pieces);
        const auto& items = crossing.get<track::TrackLevelCrossing>()->items;
        check(track::move_items(crossing, pieces, before) && std::abs(items[0].distance - 105.0) < 1e-6 && items[1].distance == 10.0,
              "moved 5 m: its item on the line 5 m on, the one on the branch (over 50 m off) left");
    }
    // Deleted: its items dropped (the scene holds the kinds).
    s.destroy(siding);
    const auto without = track::build_track({.scene = &s, .pieces = pieces, .sections = &lib, .original = &db, .ids = built.ids});
    check(without.stats.items_dropped == 2 && node_of_item(without.database, number(siding, 0)) == nullptr
              && node_of_item(without.database, number(platform, 0)) != nullptr,
          "the siding deleted: its items dropped, the platform's kept");
    // The crossing placed as a LevelCr naming its items.
    track::TrackPlacer placer;
    std::size_t placed = 0, spans_placed = 0;
    for (const auto& [_, list] : placer.place(s, pieces).tiles)
        for (const auto& p : list) {
            if (p.part.object == platform.id()) ++spans_placed;
            if (p.placement.kind == formats::WorldObjectKind::level_crossing)
                placed += p.placement.rail_items == std::vector<std::uint32_t>{number(crossing, 0), number(crossing, 1)} && p.placement.crossing_tracks == 2
                          && p.placement.crossing_parameters[0] == 30.0f && p.placement.road_items.empty();
        }
    check(placed == 1 && spans_placed == 0, "the crossing placed as a world LevelCr naming its items; the platform nothing");
}

int main() {
    network();
    own_pieces();
    turnouts();
    signals();
    speed_posts();
    chainage();
    spans();
    std::cout << (failures ? "FAILED" : "track build: all checks passed") << '\n';
    return failures ? 1 : 0;
}
