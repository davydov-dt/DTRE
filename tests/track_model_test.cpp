// The track's model (docs/editor.md, stage 4): clothoids against numerical
// integration, an alignment's plan from its intersection points (joints of
// its elements, tangents, unequal transitions, the issues), cant run out,
// the vertical profile, a piece of a TrackShape and its file, the
// components in a scene file, their labels' Russian; the section
// generator (its presets against the elements and the alignment within a
// millimetre, mistakes told with their columns, wild values caught, "To
// alignment"); lines of several tracks (two tracks on a curve: the spacing
// within a millimetre all along, a change of spacing and a crossover where
// given, the inner track's radius, the issues, split runs within a
// millimetre).

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <glm/gtc/quaternion.hpp>

#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/bundle.hpp>
#include <openrts/track/check.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/drawing.hpp>
#include <openrts/track/formula.hpp>
#include <openrts/track/geometry.hpp>
#include <openrts/track/magnet.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>
#include <openrts/ui/text.hpp>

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

// advance() against adaptive Simpson on the heading.
void clothoids() {
    struct Case {
        double length, k0, k1;
    };
    const std::vector<Case> cases{
        {100.0, 0.0, 1.0 / 300.0}, {80.0, 1.0 / 500.0, -1.0 / 200.0}, {5.0, 0.0, 1.0}, {150.0, -1.0 / 600.0, 0.0}, {40.0, 0.02, 0.02},
    };
    const track::PlanPose start{{12.5, -3.0}, 0.7};
    double worst = 0.0;
    for (const auto& c : cases) {
        const auto e = track::Element::clothoid(c.length, c.k0, c.k1);
        for (const double s : {c.length * 0.3, c.length * 0.77, c.length}) {
            const auto got = track::advance(start, e, s);
            const auto d = track::integrate_plan([&](const double t) { return start.heading + e.turn(t); }, s, 1e-10);
            // integrate_plan's (sin, cos) are (x, z) in the plan.
            const glm::dvec2 want = start.position + d;
            worst = (std::max)(worst, glm::length(got.position - want));
            check(std::abs(got.heading - (start.heading + e.turn(s))) < 1e-12, "a clothoid's heading");
        }
    }
    check(worst < 1e-6, "clothoids against numerical integration within a micrometre (" + std::to_string(worst) + " m)");
    // Arcs and skewed straights the same way.
    const auto arc = track::Element::arc(250.0, -0.3);
    const auto a = track::advance(start, arc, arc.length);
    const auto ad = track::integrate_plan([&](const double t) { return start.heading + arc.turn(t); }, arc.length, 1e-10);
    check(glm::length(a.position - (start.position + ad)) < 1e-6, "an arc against numerical integration");
    check(std::abs(arc.length - 75.0) < 1e-12 && arc.curvature(1.0) < 0.0, "an arc to the left: its length and sign");
    // A plain straight: no turn.
    const auto st = track::advance(start, track::Element::straight(10.0), 10.0);
    check(glm::length(st.position - (start.position + 10.0 * track::ahead(start.heading))) < 1e-12, "a straight");
}

void element_joints(const track::AlignmentPlan& plan, const std::string& name) {
    for (std::size_t i = 0; i + 1 < plan.elements.size(); ++i) {
        const auto& a = plan.elements[i];
        const auto& b = plan.elements[i + 1];
        const auto end = track::advance(a.start, a.element, a.element.length);
        check(glm::length(end.position - b.start.position) < 1e-9, name + ": element " + std::to_string(i) + " joins the next");
        check(std::abs(track::wrap_angle(end.heading - b.start.heading)) < 1e-9, name + ": no kink after element " + std::to_string(i));
        check(std::abs(a.chainage + a.element.length - b.chainage) < 1e-9, name + ": chainage runs on");
        check(std::abs(a.element.curvature(a.element.length) - b.element.curvature(0.0)) < 1e-12,
              name + ": no curvature jump after element " + std::to_string(i));
    }
}

double distance_to_line(const glm::dvec2& p, const glm::dvec2& a, const glm::dvec2& b) {
    const glm::dvec2 d = glm::normalize(b - a);
    const glm::dvec2 v = p - a;
    return std::abs(v.x * d.y - v.y * d.x);
}

void alignments() {
    // Two curves, the second with unequal transitions, cant at both.
    std::vector<track::AlignmentPoint> points{
        {{0.0, 0.0}},
        {{0.0, 600.0}, 800.0, 60.0, 60.0, 90.0f},
        {{500.0, 1100.0}, 600.0, 40.0, 100.0, 120.0f},
        {{500.0, 1700.0}},
    };
    const auto plan = track::plan_alignment(points);
    check(plan.issues.empty(), "a good alignment has no issues");
    // straight, clothoid, arc, clothoid, straight, clothoid, arc, clothoid, straight
    check(plan.elements.size() == 9, "two curves of transition, arc, transition: nine elements (" + std::to_string(plan.elements.size()) + ")");
    element_joints(plan, "two curves");
    // Each element on its own legs: the straights on the lines between points.
    const auto end = plan.end();
    check(glm::length(end.position - points.back().position) < 1e-6, "the alignment ends at its last point");
    check(std::abs(track::wrap_angle(end.heading - 0.0)) < 1e-9, "and heads along the last leg");
    const auto& first_curve = plan.elements[1];
    check(distance_to_line(first_curve.start.position, points[0].position, points[1].position) < 1e-9,
          "the first curve starts on the first leg");
    const auto& middle = plan.elements[4];
    check(middle.element.kind == track::ElementKind::straight, "a straight between the curves");
    check(distance_to_line(middle.start.position, points[1].position, points[2].position) < 1e-9
              && distance_to_line(track::advance(middle.start, middle.element, middle.element.length).position, points[1].position,
                                  points[2].position) < 1e-9,
          "the straight between the curves on the middle leg");
    check(std::abs(plan.elements[2].element.curvature(0.0) - 1.0 / 800.0) < 1e-12, "the first arc's radius, to the right");
    check(std::abs(plan.elements[6].element.curvature(0.0) + 1.0 / 600.0) < 1e-12, "the second arc's radius, to the left");
    check(std::abs(plan.elements[5].element.length - 40.0) < 1e-9 && std::abs(plan.elements[7].element.length - 100.0) < 1e-9,
          "unequal transitions kept");
    // The total turn: 45 degrees right, then 45 left.
    const double turn1 = plan.elements[1].element.turn(60.0) + plan.elements[2].element.turn(plan.elements[2].element.length)
                         + plan.elements[3].element.turn(60.0);
    check(std::abs(turn1 - pi / 4.0) < 1e-9, "the first curve turns by the legs' angle");
    // Cant: up along the transition in, held on the arc, down along the way out.
    const double c1 = plan.elements[1].chainage;
    check(std::abs(plan.cant(c1)) < 1e-9 && std::abs(plan.cant(c1 + 30.0) - 45.0) < 1e-9, "cant run out along the transition in");
    check(std::abs(plan.cant(plan.elements[2].chainage + 10.0) - 90.0) < 1e-9, "cant held on the arc");
    check(std::abs(plan.cant(plan.elements[7].chainage + 50.0) - 60.0) < 1e-9, "cant run out along the transition out");
    check(plan.cant(plan.elements[4].chainage + 1.0) == 0.0, "no cant on the straight");

    // Issues: a corner without a radius, transitions too long, curves overlapping.
    std::vector<track::AlignmentPoint> corner{{{0.0, 0.0}}, {{0.0, 100.0}}, {{100.0, 100.0}}};
    const auto c = track::plan_alignment(corner);
    check(c.issues.size() == 1 && c.issues[0].kind == track::AlignmentIssueKind::sharp_corner && c.issues[0].point == 1, "a sharp corner");
    check(std::abs(c.length - 200.0) < 1e-9, "a corner's length is its legs'");
    std::vector<track::AlignmentPoint> long_transitions{{{0.0, 0.0}}, {{0.0, 1000.0}, 500.0, 300.0, 300.0}, {{100.0, 2000.0}}};
    const auto t = track::plan_alignment(long_transitions);
    check(!t.issues.empty() && t.issues[0].kind == track::AlignmentIssueKind::transitions_too_long, "transitions too long reported");
    element_joints(t, "shortened transitions");
    check(glm::length(t.end().position - long_transitions.back().position) < 1e-6, "shortened transitions still reach the end");
    std::vector<track::AlignmentPoint> overlap{{{0.0, 0.0}}, {{0.0, 100.0}, 2000.0}, {{100.0, 120.0}, 2000.0}, {{200.0, 300.0}}};
    const auto o = track::plan_alignment(overlap);
    bool overlapped = false;
    for (const auto& issue : o.issues) overlapped = overlapped || issue.kind == track::AlignmentIssueKind::curves_overlap;
    check(overlapped, "curves overlapping reported");
    std::vector<track::AlignmentPoint> twice{{{0.0, 0.0}}, {{0.0, 0.0}}, {{0.0, 50.0}}};
    const auto w = track::plan_alignment(twice);
    check(w.issues.size() == 1 && w.issues[0].kind == track::AlignmentIssueKind::same_point && std::abs(w.length - 50.0) < 1e-9,
          "a point twice: left out, reported");
}

void profiles() {
    const std::vector<track::ProfilePoint> points{{0.0, 0.0, 0.0}, {100.0, 1.0, 5000.0}, {200.0, 0.0, 0.0}};
    const track::Profile profile(points);
    // The vertical curve: 5000 * 0.02 = 100 m, from 50 to 150.
    check(std::abs(profile.height(25.0) - 0.25) < 1e-12 && std::abs(profile.grade(25.0) - 0.01) < 1e-12, "on the grade before the curve");
    check(std::abs(profile.height(100.0) - 0.75) < 1e-12, "the vertical curve's middle ordinate");
    check(std::abs(profile.grade(100.0)) < 1e-12, "level at the crest");
    for (const double at : {50.0, 150.0}) {
        check(std::abs(profile.height(at - 1e-7) - profile.height(at + 1e-7)) < 1e-8, "heights run on into the curve");
        check(std::abs(profile.grade(at - 1e-7) - profile.grade(at + 1e-7)) < 1e-8, "grades run on into the curve");
    }
    check(std::abs(profile.height(250.0) + 0.5) < 1e-12, "the grade runs on past the last point");
    check(track::Profile({}).height(10.0) == 0.0, "no profile: level");
}

void pieces() {
    // A turnout of a 10 m straight and a 5 degree arc of 300 m to the right.
    formats::TrackSectionLibrary library;
    library.sections[1] = {.index = 1, .gauge = 1.5f, .length = 10.0f};
    library.sections[2] = {.index = 2, .gauge = 1.5f, .length = 26.18f, .radius = 300.0f, .angle_degrees = 5.0f, .curved = true};
    formats::TrackShapeDefinition shape;
    shape.index = 7;
    shape.file_name = "turnout.s";
    shape.main_route = 0;
    shape.clearance_distance = 25.0f;
    shape.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {1}}, {{0.0f, 0.0f, 0.0f}, 0.0f, {2}}};
    library.shapes[7] = shape;
    std::string error;
    const auto piece = track::piece_from_msts(shape, library, error);
    check(error.empty(), "a TrackShape made a piece");
    check(piece.connectors.size() == 3, "a turnout: toe, straight heel, diverging heel");
    check(piece.paths.size() == 2 && piece.paths[0].from == piece.paths[1].from && piece.paths[0].to != piece.paths[1].to,
          "both paths from the toe");
    check(std::abs(piece.connectors[0].heading - 180.0f) < 1e-4f || std::abs(piece.connectors[0].heading + 180.0f) < 1e-4f,
          "the toe faces back");
    const auto& heel = piece.connectors[piece.paths[1].to];
    const double angle = 5.0 * pi / 180.0;
    check(std::abs(heel.position.x - 300.0 * (1.0 - std::cos(angle))) < 1e-3 && std::abs(heel.position.z - 300.0 * std::sin(angle)) < 1e-3
              && std::abs(heel.heading - 5.0f) < 1e-4f,
          "the diverging heel to the right");
    check(piece.gauge == 1.5f && piece.main_route == 0u && piece.clearance == 25.0f && piece.model.path == "turnout.s",
          "gauge, main route, clearance, model");
    const auto text = track::save_piece(piece);
    const auto loaded = track::load_piece(text);
    check(loaded.ok() && loaded.issues.empty() && loaded.piece == piece, "a piece's file read back the same");
    check(!track::load_piece("{format: \"openrts.scene\"}").ok(), "not a piece's file");

    // Placed turned 90 degrees to the right (the rotation applied, as the scenes have it).
    scene::Scene s;
    auto& o = s.create("piece");
    o.transform().position = {1000.0, 50.0, -2000.0};
    o.transform().rotation = glm::angleAxis(static_cast<float>(pi / 2.0), glm::vec3(0.0f, 1.0f, 0.0f));
    const auto connectors = track::piece_connectors(piece, o.transform());
    const auto& straight = connectors[piece.paths[0].to];
    check(glm::length(straight.position - glm::dvec3(1010.0, 50.0, -2000.0)) < 1e-4, "a placed piece's heel");
    check(std::abs(straight.heading - pi / 2.0) < 1e-6, "its heading turned with it");
}

void scene_files() {
    scene::Registry registry;
    scene::register_scene_components(registry);
    track::register_track_components(registry);
    scene::Scene s;
    auto& a = s.create("alignment");
    a.transform().position = {-10718146.125, 101.5, 30254880.75};
    auto& alignment = a.add<track::TrackAlignment>();
    alignment.points = {{{0.0, 0.0}}, {{0.0, 300.0}, 600.0, 50.0, 50.0, 70.0f}, {{200.0, 600.0}}};
    alignment.profile = {{0.0, 0.0, 0.0}, {400.0, 4.0, 10000.0}, {700.0, 2.0, 0.0}};
    auto& p = s.create("piece");
    auto& piece = p.add<track::TrackPiece>();
    piece.msts_shape = 31;
    piece.joints.resize(2);
    piece.joints[0] = {{a.id()}, 1};
    alignment.end = {{p.id()}, 0};
    const auto text = scene::save_scene(s);
    const auto loaded = scene::load_scene(text, registry);
    check(loaded.ok(), "the track scene read back");
    if (!loaded.ok()) return;
    check(scene::save_scene(*loaded.scene) == text, "the track scene written back the same");
    const auto* back = loaded.scene->find(a.id());
    check(back && back->transform().position == a.transform().position, "the route's metres kept to the millimetre and finer");
    const auto* back_alignment = back ? back->get<track::TrackAlignment>() : nullptr;
    check(back_alignment && back_alignment->end == alignment.end && back_alignment->points == alignment.points,
          "an alignment's points and joint kept");
    const auto built = scene::load_built_scene(scene::build_scene(s), registry);
    check(built.ok() && scene::save_scene(*built.scene) == text, "and built");
    {
        // A line of tracks along a stretch by formulas, in a file and back.
        scene::Scene lines;
        auto& l = lines.create("line");
        l.add<track::TrackFormula>();
        auto& bundle = l.add<track::TrackBundle>();
        bundle.axis = track::BundleAxis::track_2;
        bundle.tracks.resize(3);
        bundle.tracks[2].cant = 80.0f;
        bundle.tracks[0].end = {{a.id()}, 0};
        bundle.spacing = {{0.0, 4.1, 5.3, 4.1, 0.0, track::SpacingChange::arcs}, {60.0, 4.5, 5.3, 4.1, 30.0, track::SpacingChange::cosine}};
        bundle.crossovers = {{20.0, 2, 77}};
        const auto line_text = scene::save_scene(lines);
        const auto line_back = scene::load_scene(line_text, registry);
        const auto* back_line = line_back.ok() ? line_back.scene->find(l.id()) : nullptr;
        const auto* back_bundle = back_line ? back_line->get<track::TrackBundle>() : nullptr;
        check(back_bundle && track::bundle_fields(*back_bundle) == track::bundle_fields(bundle) && scene::save_scene(*line_back.scene) == line_text,
              "a line of tracks read back as it was: " + line_text.substr(0, 400));
    }

    // Its ends in the route.
    const track::AlignmentShape shape(alignment);
    const auto ends = track::alignment_connectors(shape, a.transform());
    check(glm::length(ends[0].position - a.transform().position) < 1e-9, "an alignment starts at its object");
    check(std::abs(ends[1].position.y - (101.5 + shape.profile.height(shape.plan.length))) < 1e-9, "its end at its profile's height");
    check(glm::length(glm::dvec2(ends[1].position.x, ends[1].position.z)
                      - glm::dvec2(a.transform().position.x + 200.0, a.transform().position.z + 600.0))
              < 1e-6,
          "its end at its last point");
}

// A turnout of a 10 m straight and a 5 degree arc of 300 m to the right
// (as pieces() makes it).
track::TrackPieceDefinition turnout_piece() {
    formats::TrackSectionLibrary library;
    library.sections[1] = {.index = 1, .gauge = 1.5f, .length = 10.0f};
    library.sections[2] = {.index = 2, .gauge = 1.5f, .length = 26.18f, .radius = 300.0f, .angle_degrees = 5.0f, .curved = true};
    formats::TrackShapeDefinition shape;
    shape.index = 7;
    shape.file_name = "turnout.s";
    shape.main_route = 0;
    shape.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {1}}, {{0.0f, 0.0f, 0.0f}, 0.0f, {2}}};
    std::string error;
    return track::piece_from_msts(shape, library, error);
}

track::TrackPieceDefinition straight_piece(const float length) {
    formats::TrackSectionLibrary library;
    library.sections[1] = {.index = 1, .gauge = 1.5f, .length = length};
    formats::TrackShapeDefinition shape;
    shape.index = 1;
    shape.file_name = "straight.s";
    shape.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {1}}};
    std::string error;
    return track::piece_from_msts(shape, library, error);
}

// The magnet: a piece lands on a free connector, turning round, a
// turnout's connector chosen, the grade followed; the joints both ways.
void magnet() {
    using track::Connector;
    const auto straight = straight_piece(25.0f);
    const auto turnout = turnout_piece();
    constexpr double degrees = pi / 180.0;
    // A free end heading east, rising 10 per mille out of its track.
    const Connector end{{1000.0, 50.0, 2000.0}, pi / 2.0, 0.010, 0.0};
    const std::vector<track::MagnetTarget> targets{{end, 77, 1}};
    const track::MagnetSettings settings;

    // Near it, heading east (on from it): connector 0 lands, its heading east.
    auto at = track::piece_at({1000.8, 48.0, 2000.5}, pi / 2.0);
    auto snap = track::snap_piece(straight, at, targets, settings, 0.0);
    check(snap.has_value(), "a straight near a free end lands");
    if (snap) {
        const auto connectors = track::piece_connectors(straight, snap->placement.position, snap->placement.rotation);
        const auto fit = track::joint_fit(connectors[snap->own], end);
        check(fit.gap < 1e-9 && fit.kink < 1e-9 && fit.grade < 1e-9, "its connector exactly on the end, facing it, on its grade");
        check(!snap->turned_round && snap->own == 0, "facing on: not turned round");
        const auto& other = connectors[1 - snap->own];
        check(std::abs(other.position.y - (50.0 + 25.0 * 0.010 / std::sqrt(1.0 + 0.0001))) < 1e-6,
              "its far end up the grade (" + std::to_string(other.position.y) + ")");
        check(std::abs(other.position.x - (1000.0 + 25.0 / std::sqrt(1.0 + 0.0001))) < 1e-6, "and on east");
    }
    // Heading west (facing the wrong way): turned round about the connector.
    at = track::piece_at({1000.5, 48.0, 2000.0}, -pi / 2.0 + 5.0 * degrees);
    snap = track::snap_piece(straight, at, targets, settings, 0.0);
    check(snap && snap->turned_round && std::abs(snap->turn - 5.0 * degrees) < 1e-9, "a piece facing the wrong way turns round");
    if (snap) {
        const auto connectors = track::piece_connectors(straight, snap->placement.position, snap->placement.rotation);
        check(connectors[1 - snap->own].position.x > 1020.0, "and lies on from the end, not over its track");
    }
    // Turned 40 degrees off: not taken; far off: not taken; magnet off: not.
    at = track::piece_at({1000.5, 48.0, 2000.0}, pi / 2.0 + 40.0 * degrees);
    check(!track::snap_piece(straight, at, targets, settings, 0.0), "a heading 40 degrees off is not taken");
    at = track::piece_at({1003.0, 48.0, 2000.0}, pi / 2.0);
    check(!track::snap_piece(straight, at, targets, settings, 0.0), "3 m off is past 1.5 m");
    check(track::snap_piece(straight, at, targets, settings, 0.3).has_value(), "but within 12 pixels of 0.3 m");
    auto off = settings;
    off.on = false;
    check(!track::snap_piece(straight, track::piece_at({1000.5, 48.0, 2000.0}, pi / 2.0), targets, off, 0.0), "the magnet off");

    // A turnout: the connector moving it least. Its toe near the end: the
    // toe lands; its diverging heel near it, the heading as the heel's: the heel.
    at = track::piece_at({1000.3, 50.0, 2000.2}, pi / 2.0);
    snap = track::snap_piece(turnout, at, targets, settings, 0.0);
    check(snap && snap->own == 0 && !snap->turned_round, "a turnout's toe lands on the end (its own connector 0)");
    const auto& diverging = turnout.connectors[turnout.paths[1].to];
    // The piece placed so its diverging heel is near the end, facing it.
    const auto heel_on = track::piece_on_connector(turnout, turnout.paths[1].to, end);
    at = {heel_on.position + glm::dvec3(0.4, 0.0, -0.3), heel_on.rotation};
    snap = track::snap_piece(turnout, at, targets, settings, 0.0);
    check(snap && snap->own == turnout.paths[1].to && snap->turn < 1e-6, "its diverging heel chosen when that moves it least");
    (void)diverging;

    // The joints both ways, and parted.
    scene::Scene s;
    auto& a = s.create("a");
    auto& b = s.create("b");
    a.add<track::TrackPiece>();
    b.add<track::TrackAlignment>();
    check(track::join(a, 2, b, 0), "joined");
    const auto* ja = track::joint_of(static_cast<const scene::Object&>(a), 2);
    const auto* jb = track::joint_of(static_cast<const scene::Object&>(b), 0);
    check(ja && jb && ja->object.id == b.id() && ja->connector == 0 && jb->object.id == a.id() && jb->connector == 2, "each points at the other");
    track::unjoin(s, b, 0);
    check(!a.get<track::TrackPiece>()->joints[2].joined() && !b.get<track::TrackAlignment>()->start.joined(), "parted both ways");
    check(!track::join(a, 0, b, 5), "an alignment has two connectors");
}

// Drawing: from a connector, through points, into a connector.
void drawing() {
    using track::Connector;
    constexpr double degrees = pi / 180.0;
    const Connector from{{0.0, 10.0, 0.0}, 0.0, 0.005, 0.0};             // heading north, rising 5 per mille
    const Connector to{{300.0, 12.0, 600.0}, pi, 0.0, 0.0};               // its track goes on north: out of it south
    const std::vector<glm::dvec3> clicks{{3.0, 0.0, 150.0}, {280.0, 0.0, 300.0}};
    const track::DrawSettings settings{.radius = 400.0, .transition = 30.0};
    const auto drawn = track::draw_alignment(from, clicks, to, settings);
    check(drawn.ok(), "an alignment drawn");
    check(drawn.issues.empty(), "with nothing wrong (" + std::to_string(drawn.issues.size()) + " issues)");
    scene::Scene s;
    auto& o = s.create("drawn");
    o.transform().position = drawn.origin;
    drawn.apply(o.add<track::TrackAlignment>());
    const track::AlignmentShape shape(*o.get<track::TrackAlignment>());
    const auto ends = track::alignment_connectors(shape, o.transform());
    const auto start_fit = track::joint_fit(ends[0], from), end_fit = track::joint_fit(ends[1], to);
    check(start_fit.gap < 1e-6 && start_fit.kink < 1e-9, "it starts on the connector, along its heading");
    check(end_fit.gap < 1e-6 && end_fit.kink < 1e-6, "and ends on the other, into it (" + std::to_string(end_fit.gap) + " m, "
                                                         + std::to_string(end_fit.kink / degrees) + " degrees)");
    check(start_fit.grade < 1e-9 && end_fit.grade < 1e-9, "the grades kept at both ends");
    check(std::abs(drawn.points[1].position.x) < 1e-9, "the first corner on the connector's line");
    // A corner whose legs are short: its radius less, the curves apart.
    const std::vector<glm::dvec3> tight{{0.0, 0.0, 40.0}, {40.0, 0.0, 60.0}};
    const auto small = track::draw_alignment(from, tight, std::nullopt, {.radius = 1000.0});
    check(small.ok() && small.issues.empty() && small.points[1].radius < 1000.0, "a tight corner's radius made less");
    check(!track::draw_alignment(from, {}, std::nullopt, settings).ok(), "a connector alone is not an alignment");
    // Into a connector, the last place already on its line: that place is
    // the corner there with the radius asked, as the first is on the
    // start's line; no second corner halfway (its legs halved, the curve
    // came out four times tighter: the acceptance, 2026-12-25).
    {
        const double out = 190.0 * degrees; // out of its track: south, a little west
        const Connector into{{100.0, 0.0, 300.0}, out, 0.0, 0.0};
        const glm::dvec3 corner{100.0 + 40.0 * std::sin(out) + 0.0001, 0.0, 300.0 + 40.0 * std::cos(out)};
        const std::vector<glm::dvec3> places{{0.0, 0.0, 0.0}, corner};
        const auto on_line = track::draw_alignment(std::nullopt, places, into, {.radius = 200.0, .transition = 0.0});
        check(on_line.ok() && on_line.issues.empty() && on_line.points.size() == 3, "a place on the end's line is its corner ("
                                                                                       + std::to_string(on_line.points.size()) + " points)");
        check(on_line.points.size() == 3 && std::abs(on_line.points[1].radius - 200.0) < 1e-9, "with the radius asked");
        const std::vector<glm::dvec3> beside{{0.0, 0.0, 0.0}, {corner.x + 3.0, 0.0, corner.z}};
        check(track::draw_alignment(std::nullopt, beside, into, {.radius = 200.0}).points.size() == 4, "a place off the line: a corner of its own on it");
    }
    // Two connectors facing each other on one line: a straight, no corners.
    {
        const Connector a{{0.0, 5.0, 0.0}, 0.0, 0.0, 0.0};
        const Connector b{{0.000005, 5.0, 500.0}, pi + 2e-7, 0.0, 0.0};
        const auto straight = track::draw_alignment(a, {}, b, settings);
        check(straight.ok() && straight.issues.empty() && straight.points.size() == 2, "facing connectors on one line joined by a straight ("
                                                                                          + std::to_string(straight.points.size()) + " points)");
        const Connector off{{0.5, 5.0, 500.0}, pi, 0.0, 0.0};
        check(track::draw_alignment(a, {}, off, settings).points.size() == 4, "half a metre apart: a corner on each one's line");
    }

    // Its centre line for the game: on the alignment, heights and roll.
    auto& cant = o.get<track::TrackAlignment>()->points[1].cant;
    cant = 100.0f;
    const track::AlignmentShape canted(*o.get<track::TrackAlignment>());
    const auto curve = track::alignment_curve(canted, o.transform(), 1.0);
    check(curve.samples.size() > 600 && std::abs(curve.samples.back().s - canted.plan.length) < 1e-3, "sampled along its length");
    double worst = 0.0, roll = 0.0;
    for (const auto& sample : curve.samples) {
        const auto pose = track::alignment_pose(canted, o.transform(), sample.s);
        const glm::dvec3 p = o.transform().position + glm::dvec3(sample.position[0], sample.position[1], sample.position[2]);
        worst = (std::max)(worst, glm::length(p - pose.position));
        roll = (std::max)(roll, std::abs(static_cast<double>(sample.roll)));
    }
    check(worst < 1e-3, "its samples on the alignment (" + std::to_string(worst) + " m)");
    check(std::abs(roll - std::atan(0.1 / 1.5)) < 1e-6, "100 mm of cant a roll");
    const auto again = track::alignment_curve(canted, o.transform(), 1.0);
    check(again.hash == curve.hash && track::alignment_curve(shape, o.transform(), 1.0).hash != curve.hash, "its hash tells curves apart");
}

void labels_in_russian() {
    std::set<std::string_view> known;
    for (const auto& [english, russian] : ui::russian_texts()) known.insert(english);
    std::size_t labels = 0;
    for (const auto* type : {&reflect::type_of<track::TrackPiece>(), &reflect::type_of<track::TrackAlignment>(),
                             &reflect::type_of<track::TrackJoint>(), &reflect::type_of<track::AlignmentPoint>(),
                             &reflect::type_of<track::ProfilePoint>(), &reflect::type_of<track::TrackPieceDefinition>(),
                             &reflect::type_of<track::PiecePath>(), &reflect::type_of<track::PieceElement>(),
                             &reflect::type_of<track::PieceConnector>(), &reflect::type_of<track::TrackFormula>(),
                             &reflect::type_of<track::TrackBundle>(), &reflect::type_of<track::BundleSpacing>(),
                             &reflect::type_of<track::BundleTrack>(), &reflect::type_of<track::BundleCrossover>()}) {
        for (const auto& m : type->members) {
            for (const auto text : {m.meta.label, m.meta.unit}) {
                bool letters = false;
                for (const char ch : text) letters = letters || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
                if (!letters) continue;
                ++labels;
                check(known.contains(text), "no Russian for \"" + std::string(text) + "\" (" + type->name + "." + m.name + ")");
            }
        }
    }
    check(labels > 30, "the track's labels walked");
}

double wrap_angle_test(const double a) { return std::remainder(a, 2.0 * std::numbers::pi); }

// A crossover of the test: two straights of 25 m 4.1 m apart, a reverse
// curve from the left one's start to the right one's end.
track::TrackPieceDefinition test_crossover(const double spacing) {
    track::TrackPieceDefinition x;
    x.name = "crossover";
    const float half = static_cast<float>(spacing / 2.0);
    x.connectors = {{{-half, 0.0f, 0.0f}, 180.0f}, {{-half, 0.0f, 25.0f}, 0.0f}, {{half, 0.0f, 0.0f}, 180.0f}, {{half, 0.0f, 25.0f}, 0.0f}};
    track::PieceElement straight{track::ElementKind::straight, 25.0f};
    x.paths.push_back({{-half, 0.0f, 0.0f}, 0.0f, {straight}, 0, 1});
    x.paths.push_back({{half, 0.0f, 0.0f}, 0.0f, {straight}, 2, 3});
    const double turn = 2.0 * std::atan(spacing / 25.0);
    const double radius = 12.5 / std::sin(turn);
    track::PieceElement out{track::ElementKind::arc, 0.0f, static_cast<float>(radius), static_cast<float>(turn * 180.0 / std::numbers::pi)};
    track::PieceElement back = out;
    back.angle = -out.angle;
    x.paths.push_back({{-half, 0.0f, 0.0f}, 0.0f, {out, back}, 0, 3});
    x.model.path = "TestXover.s";
    return x;
}

// A turnout: a straight of 10 m and a 5 degree arc of 300 m to the right
// (to the left with `left`) from one toe.
track::TrackPieceDefinition test_turnout(const bool left) {
    track::TrackPieceDefinition t;
    t.name = left ? "turnout left" : "turnout right";
    const double angle = 5.0 * std::numbers::pi / 180.0;
    const auto side = static_cast<float>(300.0 * (1.0 - std::cos(angle)) * (left ? -1.0 : 1.0));
    const auto along = static_cast<float>(300.0 * std::sin(angle));
    t.connectors = {{{0.0f, 0.0f, 0.0f}, 180.0f}, {{0.0f, 0.0f, 10.0f}, 0.0f}, {{side, 0.0f, along}, left ? -5.0f : 5.0f}};
    t.paths.push_back({{0.0f, 0.0f, 0.0f}, 0.0f, {{track::ElementKind::straight, 10.0f}}, 0, 1});
    t.paths.push_back({{0.0f, 0.0f, 0.0f}, 0.0f, {{track::ElementKind::arc, 0.0f, 300.0f, left ? -5.0f : 5.0f}}, 0, 2});
    t.main_route = 0;
    t.model.path = left ? "TestPntLft.s" : "TestPntRgt.s";
    return t;
}

// The farthest of a run's samples from another run's line (its segments).
double off_line(const track::BundleSample& p, const std::vector<track::BundleSample>& line, std::size_t near) {
    double best = 1e9;
    const std::size_t from = near > 40 ? near - 40 : 0, to = std::min(line.size() - 1, near + 40);
    for (std::size_t i = from; i < to; ++i) {
        const glm::dvec2 a(line[i].position.x, line[i].position.z), b(line[i + 1].position.x, line[i + 1].position.z);
        const glm::dvec2 q(p.position.x, p.position.z);
        const double t = std::clamp(glm::dot(q - a, b - a) / glm::dot(b - a, b - a), 0.0, 1.0);
        best = std::min(best, glm::length(q - (a + t * (b - a))));
    }
    return best;
}

void bundles() {
    const auto piece = std::make_shared<const track::TrackPieceDefinition>(test_crossover(4.1));
    const auto geometry = track::crossover_geometry(*piece);
    check(geometry && std::abs(geometry->spacing() - 4.1) < 1e-6 && std::abs(geometry->length - 25.0) < 1e-6 && geometry->connectors[1] == 1
              && geometry->connectors[2] == 2,
          "the crossover's lines, length and connectors");
    {
        track::TrackPieceDefinition straight;
        straight.connectors = {{{0.0f, 0.0f, 0.0f}, 180.0f}, {{0.0f, 0.0f, 25.0f}, 0.0f}};
        straight.paths.push_back({{0.0f, 0.0f, 0.0f}, 0.0f, {{track::ElementKind::straight, 25.0f}}, 0, 1});
        check(!track::crossover_geometry(straight), "a straight is no crossover");
    }
    const auto right_turnout = std::make_shared<const track::TrackPieceDefinition>(test_turnout(false));
    const auto left_turnout = std::make_shared<const track::TrackPieceDefinition>(test_turnout(true));
    const track::PieceSource pieces = [piece, right_turnout, left_turnout](const track::TrackPiece& p) -> std::shared_ptr<const track::TrackPieceDefinition> {
        if (!p.msts_shape) return nullptr;
        return *p.msts_shape == 9 ? piece : *p.msts_shape == 11 ? right_turnout : *p.msts_shape == 12 ? left_turnout : nullptr;
    };
    {
        // A turnout's geometry: its toe, straight heel, diverging end.
        const auto t = track::turnout_geometry(*right_turnout);
        const double angle = 5.0 * std::numbers::pi / 180.0;
        check(t && t->toe == 0 && t->straight == 1 && t->diverging == 2 && std::abs(t->length - 10.0) < 1e-6
                  && std::abs(t->side - 300.0 * (1.0 - std::cos(angle))) < 1e-4 && std::abs(t->along - 300.0 * std::sin(angle)) < 1e-4
                  && std::abs(t->angle - angle) < 1e-6,
              "a right-hand turnout's geometry");
        const auto l = track::turnout_geometry(*left_turnout);
        check(l && l->side < 0.0 && l->angle < 0.0, "a left-hand one aside to the left");
        check(!track::turnout_geometry(*piece) && !track::crossover_geometry(*right_turnout), "a crossover is no turnout, a turnout no crossover");
        const auto length = t ? track::turnout_crossover_length(*t, 4.1) : std::nullopt;
        const double expected = 2.0 * 300.0 * std::sin(angle) + (4.1 - 2.0 * 300.0 * (1.0 - std::cos(angle))) / std::tan(angle);
        check(length && std::abs(*length - expected) < 1e-6, "two turnouts and a straight: " + std::to_string(length.value_or(0.0)));
        check(t && !track::turnout_crossover_length(*t, 2.0), "a gap too narrow for two turnouts");
    }

    // The axis: a straight, a curve of 500 m to the right with transitions of
    // 50 m (45 degrees), a straight.
    scene::Scene s;
    auto& o = s.create("line");
    o.transform().position = {1000.0, 50.0, 2000.0};
    auto& alignment = o.add<track::TrackAlignment>();
    alignment.points = {{{0.0, 0.0}}, {{0.0, 400.0}, 500.0, 50.0, 50.0, 0.0f}, {{400.0, 800.0}}};
    auto& bundle = o.add<track::TrackBundle>();
    bundle.axis = track::BundleAxis::track_1;
    bundle.tracks.resize(2);
    // 4.1 m, widened to 5.3 m over 100 m before 800 m (on the straight after
    // the curve), by two arcs; a crossover from 20 to 45 m.
    bundle.spacing = {{0.0, 4.1}, {800.0, 5.3, 4.1, 4.1, 100.0, track::SpacingChange::arcs}};
    bundle.crossovers = {{20.0, 1, 9}};
    const auto shape = track::bundle_shape(o, pieces);
    check(shape && shape->ok() && shape->tracks() == 2, "a line of two tracks");
    if (!shape || !shape->ok()) return;
    const double length = shape->length();
    check(length > 850.0, "its axis's length: " + std::to_string(length));
    check(shape->issues().empty(), "no issues" + (shape->issues().empty() ? std::string() : ": " + track::bundle_issue_message(shape->issues().front())));
    check(shape->runs().size() == 4 && shape->crossovers().size() == 1, "each track cut by the crossover: 4 runs");
    const auto run_of = [&](const std::uint32_t track, const bool first) -> const track::BundleRun* {
        for (const auto& run : shape->runs())
            if (run.track == track && (first ? run.from == 0.0 : run.to == length)) return &run;
        return nullptr;
    };
    const auto* left_after = run_of(0, false);
    const auto* right_after = run_of(1, false);
    check(left_after && right_after && std::abs(left_after->from - 45.0) < 1e-9 && left_after->from_crossover == 0u, "the runs after the crossover");
    if (!left_after || !right_after) return;
    // The spacing within a millimetre all along: 4.1 m before the change,
    // 5.3 m after, between in it.
    double worst_before = 0.0, worst_after = 0.0;
    std::size_t index = 0;
    for (const auto& p : right_after->samples) {
        while (index + 1 < left_after->samples.size() && left_after->samples[index].s < p.s) ++index;
        const double d = off_line(p, left_after->samples, index);
        if (p.s < 699.0) worst_before = std::max(worst_before, std::abs(d - 4.1));
        if (p.s > 801.0) worst_after = std::max(worst_after, std::abs(d - 5.3));
        if (p.s > 700.5 && p.s < 799.5) check(d > 4.1 - 1e-3 && d < 5.3 + 1e-3, "the spacing between in the change");
    }
    check(worst_before < 0.001, "4.1 m within a millimetre to the change (" + std::to_string(worst_before * 1000.0) + " mm)");
    check(worst_after < 0.001, "5.3 m within a millimetre after it (" + std::to_string(worst_after * 1000.0) + " mm)");
    check(std::abs(shape->gap(0, 750.0) - 4.7) < 1e-9 && std::abs(shape->gap(0, 800.0) - 5.3) < 1e-9 && std::abs(shape->gap(0, 700.0) - 4.1) < 1e-9,
          "two arcs: halfway at the middle, the gap reached at its point");
    check(std::abs(shape->offset(0, 300.0)) < 1e-12 && std::abs(shape->offset(1, 300.0) - 4.1) < 1e-12, "track 1 the axis, track 2 to its right");
    // The inner track (the right one of a right curve) tighter: 500 - 4.1.
    check(std::abs(shape->sharpest()[0] - 500.0) < 0.05 && std::abs(shape->sharpest()[1] - 495.9) < 0.05,
          "the inner track's radius 495.9 m: " + std::to_string(shape->sharpest()[1]));
    // The crossover: the runs' ends on its connectors.
    const auto& x = shape->crossovers().front();
    scene::Transform placed;
    placed.position = x.pieces[0].position;
    placed.rotation = glm::quat(x.pieces[0].rotation);
    const auto ends = track::piece_connectors(*piece, placed);
    double worst_gap = 0.0, worst_kink = 0.0;
    for (const auto& run : shape->runs()) {
        if (run.to_crossover) {
            const auto fit = track::joint_fit(run.end(), ends[run.to_connector]);
            worst_gap = std::max(worst_gap, fit.gap);
            worst_kink = std::max(worst_kink, fit.kink);
        }
        if (run.from_crossover) {
            const auto fit = track::joint_fit(run.start(), ends[run.from_connector]);
            worst_gap = std::max(worst_gap, fit.gap);
            worst_kink = std::max(worst_kink, fit.kink);
        }
    }
    check(worst_gap < 0.001 && worst_kink < 0.01 * std::numbers::pi / 180.0,
          "the crossover meets the runs within a millimetre: " + std::to_string(worst_gap) + " m");
    // The line's connectors and joints: track n's start 2n, end 2n + 1.
    const auto connectors = track::object_connectors(o, pieces);
    check(connectors.size() == 4 && connectors[3].index == 3 && glm::length(connectors[3].connector.position - right_after->samples.back().position) < 1e-9,
          "four connectors, the tracks' ends");
    check(track::joint_of(o, 3) == &bundle.tracks[1].end && track::joint_of(o, 4) == nullptr, "a track's end its joint");

    // Split: each run a chain of arcs within a millimetre.
    for (const auto* run : {left_after, right_after}) {
        const auto fit = track::fit_alignment(run->samples);
        track::TrackAlignment fitted;
        fitted.points = fit.points;
        fitted.profile = fit.profile;
        const track::AlignmentShape fitted_shape(fitted);
        std::string told;
        for (const auto& issue : fitted_shape.plan.issues) {
            told += " " + std::to_string(static_cast<int>(issue.kind)) + "@" + std::to_string(issue.point);
            const auto& q = fit.points[std::min(issue.point, fit.points.size() - 1)];
            told += "(r " + std::to_string(q.radius) + ")";
        }
        check(fitted_shape.plan.issues.empty(), "the fitted alignment has no issues:" + told);
        scene::Transform at;
        at.position = fit.origin;
        double worst = 0.0;
        for (const auto& p : run->samples) worst = std::max(worst, glm::length(track::alignment_pose(fitted_shape, at, p.sigma).position - p.position));
        const auto end = track::alignment_connectors(fitted_shape, at)[1];
        const auto fit_end = track::joint_fit(end, run->end());
        check(fit.deviation < 0.001 && worst < 0.002 && fit_end.gap < 0.001,
              "a run fitted within a millimetre (" + std::to_string(fit.deviation * 1000.0) + " mm, along " + std::to_string(worst * 1000.0) +
                  " mm, " + std::to_string(fit.points.size()) + " points)");
        check(std::abs(wrap_angle_test(end.heading - run->end().heading)) < 0.01 * std::numbers::pi / 180.0, "its end along the run's");
    }

    // Issues: a crossover on the wider gap, one past the end, one unknown.
    bundle.crossovers = {{20.0, 1, 9}, {820.0, 1, 9}, {length - 10.0, 1, 9}, {300.0, 1, 5}};
    bundle.axis = track::BundleAxis::middle;
    const auto troubled = track::bundle_shape(o, pieces);
    check(troubled && troubled->crossovers().size() == 2 && troubled->issues().size() >= 4, "the crossovers that do not fit told");
    if (troubled) {
        std::string all;
        for (const auto& issue : troubled->issues()) all += track::bundle_issue_message(issue) + "; ";
        check(all.find("the gap at 820.0 m is 5.300 m, its own 4.100 m") != std::string::npos, "the gap not the crossover's own: " + all);
        check(all.find("does not fit inside the line") != std::string::npos && all.find("shape 5 is not in the library") != std::string::npos,
              "past the end, not in the library");
        check(std::abs(troubled->offset(0, 300.0) + 2.05) < 1e-12 && std::abs(troubled->offset(1, 300.0) - 2.05) < 1e-12, "the middle the axis");
    }

    // Crossovers of two turnouts on a straight line of two tracks: a
    // right-hand pair from track 1 forward to track 2 at 50 m, a left-hand
    // pair from track 2 forward to track 1 at 200 m.
    {
        scene::Scene t;
        auto& to = t.create("turnouts");
        to.transform().position = {-300.0, 20.0, 700.0};
        to.transform().rotation = glm::angleAxis(0.3, glm::dvec3(0.0, 1.0, 0.0));
        auto& straight_axis = to.add<track::TrackAlignment>();
        straight_axis.points = {{{0.0, 0.0}}, {{0.0, 400.0}}};
        straight_axis.profile = {{0.0, 0.0, 0.0}, {400.0, 4.0, 0.0}};
        auto& pair = to.add<track::TrackBundle>();
        pair.axis = track::BundleAxis::track_1;
        pair.tracks.resize(2);
        pair.crossovers = {{50.0, 1, 11}, {200.0, 1, 12}};
        const auto laid = track::bundle_shape(to, pieces);
        check(laid && laid->ok() && laid->issues().empty() && laid->crossovers().size() == 2 && laid->links().size() == 2,
              "two crossovers of two turnouts, a straight in each" +
                  (laid && !laid->issues().empty() ? ": " + track::bundle_issue_message(laid->issues().front()) : std::string()));
        if (laid && laid->crossovers().size() == 2 && laid->links().size() == 2) {
            const double angle = 5.0 * std::numbers::pi / 180.0;
            const double between = (4.1 - 2.0 * 300.0 * (1.0 - std::cos(angle))) / std::sin(angle);
            check(std::abs(laid->links()[0].length() - between) < 1e-3, "the straight between them: " + std::to_string(laid->links()[0].length()));
            const auto& first = laid->crossovers()[0];
            const auto& second = laid->crossovers()[1];
            check(first.turnout && first.pieces.size() == 2 && first.cuts[0].track == 0 && first.cuts[1].track == 1 && second.cuts[0].track == 1
                      && second.cuts[1].track == 0,
                  "right-hand from track 1, left-hand from track 2");
            check(laid->runs().size() == 6, "each track cut twice: 6 runs, " + std::to_string(laid->runs().size()));
            // Every run's and straight's end on its piece's connector.
            double gap_worst = 0.0, kink_worst = 0.0;
            const auto meet = [&](const track::Connector& end, const std::size_t crossover, const std::uint32_t piece_index,
                                  const std::uint32_t connector) {
                const auto& lying = laid->crossovers()[crossover].pieces[piece_index];
                const auto fit = track::joint_fit(end, track::piece_connectors(*lying.piece, lying.position, lying.rotation)[connector]);
                gap_worst = std::max(gap_worst, fit.gap);
                kink_worst = std::max(kink_worst, fit.kink);
            };
            std::size_t met = 0;
            for (const auto* list : {&laid->runs(), &laid->links()})
                for (const auto& run : *list) {
                    if (run.from_crossover) {
                        meet(run.start(), *run.from_crossover, run.from_piece, run.from_connector);
                        ++met;
                    }
                    if (run.to_crossover) {
                        meet(run.end(), *run.to_crossover, run.to_piece, run.to_connector);
                        ++met;
                    }
                }
            check(met == 12 && gap_worst < 0.001 && kink_worst < 0.01 * std::numbers::pi / 180.0,
                  "runs and straights meet the turnouts within 1 mm and 0.01 degrees (on a grade of 10 per mille): " + std::to_string(met) +
                      " ends, " + std::to_string(gap_worst * 1000.0) + " mm, " + std::to_string(kink_worst * 180.0 / std::numbers::pi) + " deg");
        }
        // Checked (part 5): its four ends free, nothing else.
        {
            const auto checked = track::check_track(t, pieces, {});
            std::string kinds;
            for (const auto& issue : checked.issues) kinds += std::string(track::track_issue_kind_key(issue.kind)) + ": " + track::track_issue_message(issue) + "; ";
            check(checked.issues.size() == 4
                      && std::all_of(checked.issues.begin(), checked.issues.end(),
                                     [](const track::TrackIssue& i) { return i.kind == track::TrackIssueKind::free_end; }),
                  "the line of turnouts checked: its four free ends only, " + kinds);
        }
        pair.spacing = {{0.0, 2.0}};
        const auto narrow = track::bundle_shape(to, pieces);
        std::string all;
        if (narrow)
            for (const auto& issue : narrow->issues()) all += track::bundle_issue_message(issue) + "; ";
        check(narrow && narrow->crossovers().empty() && all.find("too narrow for two turnouts") != std::string::npos, "a gap too narrow told: " + all);
    }

    // A change of spacing over the axis's curvature jump (a curve with no
    // transition): the kink told, no false radius from it. The steepest of
    // the change (0.048) at the jump: 0.048 * 4.7 / 300 radians, 0.043
    // degrees.
    {
        scene::Scene j;
        auto& jo = j.create("jump");
        auto& sharp = jo.add<track::TrackAlignment>();
        sharp.points = {{{0.0, 0.0}}, {{0.0, 400.0}, 300.0, 0.0, 0.0, 0.0f}, {{200.0, 700.0}}};
        auto& wide = jo.add<track::TrackBundle>();
        wide.axis = track::BundleAxis::track_1;
        wide.tracks.resize(2);
        const double curve_start = 400.0 - 300.0 * std::tan(std::atan2(200.0, 300.0) / 2.0);
        wide.spacing = {{0.0, 4.1}, {curve_start + 25.0, 5.3, 4.1, 4.1, 50.0, track::SpacingChange::arcs}};
        const auto jumped = track::bundle_shape(jo, pieces);
        check(jumped && jumped->ok(), "a line over a curve with no transition");
        if (jumped) {
            std::size_t kinks = 0, radii = 0;
            for (const auto& issue : jumped->issues()) {
                const auto text = track::bundle_issue_message(issue);
                if (text.find("kinks by") != std::string::npos) ++kinks;
                if (text.find("radius") != std::string::npos) ++radii;
            }
            check(kinks == 1 && radii == 0, "track 2's kink told, no radius under the limit: " + std::to_string(kinks) + " " + std::to_string(radii));
            check(jumped->sharpest()[1] > 180.0 && jumped->sharpest()[1] < 200.0,
                  "its radius the curve's and the change's: " + std::to_string(jumped->sharpest()[1]));
        }
    }

    // A formula's axis: an arc of 300 m to the left; three tracks, the
    // outer left one tighter.
    scene::Scene f;
    auto& fo = f.create("formula line");
    auto& stretch = fo.add<track::TrackFormula>();
    stretch.length = 200.0;
    stretch.curvature = "1/300";
    auto& three = fo.add<track::TrackBundle>();
    three.tracks.resize(3);
    three.axis = track::BundleAxis::track_2;
    const auto formula_line = track::bundle_shape(fo, pieces);
    check(formula_line && formula_line->ok() && formula_line->runs().size() == 3, "a line along a formula");
    if (formula_line)
        check(std::abs(formula_line->sharpest()[0] - 295.9) < 0.05 && std::abs(formula_line->sharpest()[2] - 304.1) < 0.05,
              "a left curve: the left track the inner: " + std::to_string(formula_line->sharpest()[0]));
    three.tracks.resize(5);
    const auto too_many = track::bundle_shape(fo, pieces);
    check(too_many && !too_many->ok() && !too_many->issues().empty(), "five tracks refused");
}

void formulas() {
    // The clothoid preset against the geometry's clothoid: within a millimetre.
    track::FormulaText text;
    track::PresetSettings settings;
    settings.radius = 300.0;
    settings.transition = 120.0;
    settings.cant = 90.0;
    settings.left = false;
    track::apply_preset(text, track::FormulaPreset::clothoid, settings);
    check(text.length == 120.0 && text.preset == "clothoid", "the clothoid preset: its length and name");
    const track::FormulaShape clothoid(text);
    check(clothoid.ok(), "the clothoid preset runs");
    const auto element = track::Element::clothoid(120.0, 0.0, 1.0 / 300.0); // right positive
    double worst = 0.0;
    for (int i = 0; i <= 120; ++i) {
        const double s = i;
        const auto f = clothoid.at(s);
        const auto e = track::advance({}, element, s);
        worst = std::max(worst, glm::length(f.position - e.position));
        if (i == 120) {
            check(std::abs(f.heading - e.heading) < 1e-9, "the clothoid's heading at its end");
            check(std::abs(f.curvature - 1.0 / 300.0) < 1e-12, "a right curve's curvature positive at the end");
            check(std::abs(f.cant - 90.0) < 1e-9, "the cant run out to 90 mm");
        }
    }
    check(worst < 1e-3, "the clothoid preset within a millimetre of the clothoid (" + std::to_string(worst) + " m)");
    check(worst < 1e-6, "and within a micrometre in fact (" + std::to_string(worst) + " m)");
    // Into an alignment: a transition alone, within a millimetre.
    const auto as_alignment = track::formula_to_alignment(clothoid);
    check(as_alignment.ok(), "the clothoid goes into an alignment: " + as_alignment.error);
    if (as_alignment.ok()) {
        track::TrackAlignment alignment;
        alignment.points = as_alignment.points;
        alignment.profile = as_alignment.profile;
        const track::AlignmentShape shape(alignment);
        check(shape.plan.issues.empty(), "the alignment of the clothoid has no issues");
        double off = 0.0;
        for (int i = 0; i <= 120; ++i) off = std::max(off, glm::length(shape.plan.at(i).position - clothoid.at(i).position));
        check(off < 1e-3, "the alignment's clothoid within a millimetre of the preset's (" + std::to_string(off) + " m)");
        check(as_alignment.points.size() == 3 && std::abs(as_alignment.points[1].radius - 300.0) < 1e-6
                  && std::abs(as_alignment.points[1].transition_in - 120.0) < 1e-6,
              "the alignment: one curve of 300 m with a 120 m transition in");
    }

    // A whole curve to the left: transitions, arc, transitions; it goes into
    // an alignment within a millimetre, its cant too.
    settings.left = true;
    settings.radius = 500.0;
    settings.transition = 100.0;
    settings.length = 1000.0;
    settings.cant = 100.0;
    track::apply_preset(text, track::FormulaPreset::whole_curve, settings);
    const track::FormulaShape whole(text);
    check(whole.ok(), "the whole curve runs");
    const double turn = (1000.0 - 100.0) / 500.0; // the arc's 800 m and half of each transition
    check(std::abs(whole.end().heading + turn) < 1e-9, "a left curve turns the heading down by its angle");
    check(whole.at(500.0).curvature < 0.0, "a left curve's curvature negative (the track's right positive)");
    const auto whole_alignment = track::formula_to_alignment(whole);
    check(whole_alignment.ok() && whole_alignment.deviation < 1e-3,
          "the whole curve into an alignment within a millimetre: " + whole_alignment.error + " " + std::to_string(whole_alignment.deviation));
    check(whole_alignment.points.size() == 3 && std::abs(whole_alignment.points[1].cant - 100.0f) < 1e-3f, "its point keeps the cant");

    // A jump of curvature (an arc straight off a straight), by a radius.
    track::FormulaText jump;
    jump.length = 100.0;
    jump.by_radius = true;
    jump.curvature = "if s < 50 then 0 else 300";
    const track::FormulaShape jumped(jump);
    check(jumped.ok(), "a jump of curvature is integrated");
    {
        const double a = 50.0 / 300.0;
        const glm::dvec2 expected{-(300.0 - 300.0 * std::cos(a)), 50.0 + 300.0 * std::sin(a)};
        const double off = glm::length(jumped.end().position - expected);
        check(off < 1e-3, "straight then arc: within a millimetre of the circle (" + std::to_string(off) + " m)");
        check(!jumped.breaks().empty(), "the jump is a break of the samples");
        const auto a2 = track::formula_to_alignment(jumped);
        check(a2.ok() && a2.points.size() == 3 && std::abs(a2.points[1].radius - 300.0) < 1e-6,
              "straight then arc into an alignment: " + a2.error);
    }

    // Bloss's transition is no clothoid: not into an alignment.
    track::apply_preset(text, track::FormulaPreset::bloss, settings);
    const track::FormulaShape bloss(text);
    check(bloss.ok(), "Bloss's transition runs");
    check(std::abs(bloss.end().curvature + 1.0 / 500.0) < 1e-12, "Bloss's ends at the arc's curvature");
    check(!track::formula_to_alignment(bloss).ok(), "Bloss's does not go into an alignment");
    // Every preset runs, both ways.
    for (const bool left : {false, true})
        for (std::size_t i = 0; i < track::formula_preset_count; ++i) {
            track::FormulaText t;
            settings.left = left;
            track::apply_preset(t, static_cast<track::FormulaPreset>(i), settings);
            const track::FormulaShape shape(t);
            check(shape.ok(), std::string("the preset ") + track::formula_preset_key(static_cast<track::FormulaPreset>(i)) + " runs");
            check(track::formula_preset_of(t.preset) == static_cast<track::FormulaPreset>(i), "a preset's key read back");
        }

    // Grades: from the neighbours, or a formula.
    track::FormulaText graded;
    graded.length = 200.0;
    graded.grade_start = 10.0;
    graded.grade_end = 10.0;
    check(std::abs(track::FormulaShape(graded).end().height - 2.0) < 1e-9, "a grade of 10 per mille rises 2 m in 200 m");
    graded.grade_end = 0.0;
    const track::FormulaShape easing(graded);
    check(std::abs(easing.end().height - 1.0) < 1e-9 && std::abs(easing.end().grade) < 1e-12, "a grade eased to level: a vertical curve");
    const auto eased = track::formula_to_alignment(easing);
    check(eased.ok() && eased.profile.size() == 3 && std::abs(eased.profile[1].radius - 20000.0) < 1e-6,
          "the eased grade into a profile: a vertical curve of 20 km: " + eased.error);
    graded.grade = "5";
    check(std::abs(track::FormulaShape(graded).end().height - 1.0) < 1e-9, "a grade formula of 5 per mille");

    // Mistakes: told with their column, nothing made.
    const auto column = [](const std::string& formula) -> std::optional<std::size_t> {
        const auto error = track::check_formula(formula, track::FormulaField::curvature);
        return error ? error->column : std::nullopt;
    };
    check(column("1/300 +* s") == 8u, "a mistake told at its column (the second operator)");
    check(column("1/300") == std::nullopt, "a good formula has no mistake");
    check(column("x / 300") == 1u, "an unknown name told at its column");
    check(column("s / (L") == 7u, "an unclosed bracket told at the end");
    check(column("1, 2") == 4u, "two values: the second one's column");
    check(track::check_formula("", track::FormulaField::grade) == std::nullopt, "an empty grade is no mistake");
    check(track::check_formula("", track::FormulaField::cant).has_value(), "an empty cant is");
    {
        track::FormulaText bad;
        bad.curvature = "1/300 +* s";
        const track::FormulaShape shape(bad);
        check(!shape.ok() && !shape.errors().empty() && shape.errors().front().column == 8u
                  && shape.errors().front().field == track::FormulaField::curvature,
              "a shape with a mistake: none, the mistake with its column");
    }
    // Wild values: caught where they come.
    const auto wild = [](std::string curvature, const bool by_radius = false, std::string cant = "0") {
        track::FormulaText t;
        t.length = 100.0;
        t.curvature = std::move(curvature);
        t.by_radius = by_radius;
        t.cant = std::move(cant);
        return track::FormulaShape(t);
    };
    {
        const auto shape = wild("1/(s - 50)");
        check(!shape.ok() && shape.errors().front().at && std::abs(*shape.errors().front().at - 50.0) < 1.0,
              "a curvature running wild near s = 50 caught there");
    }
    check(!wild("1/0").ok(), "1/0 caught");
    check(!wild("nil").ok(), "a value that is no number caught");
    check(!wild("0", true, "math.huge").ok(), "an infinite cant caught");
    check(!wild("0.5", true).ok(), "a radius of half a metre caught");
    check(!wild("error('no')").ok() && wild("error('no')").errors().front().message == "only s, L and math can be used", "a name not allowed");
    {
        const auto shape = wild("math.max() + s");
        const std::string told = shape.errors().empty() ? std::string() : track::formula_error_message(shape.errors().front());
        check(!shape.ok() && told.find("max") != std::string::npos && shape.errors().front().at == 0.0, "a script's error told, at s = 0: " + told);
    }
    // Luau's commonest messages come as templates with their parts (the
    // window has their Russian).
    {
        const auto open = track::check_formula("(s + 1", track::FormulaField::curvature);
        check(open && open->message == "%s at column %s is not closed: %s expected, got %s"
                  && open->arguments == std::vector<std::string>{"'('", "1", "')'", "<eof>"},
              "an unclosed bracket told with its column in the formula: "
                  + (open ? track::formula_error_message(*open) + " " + std::to_string(open->arguments.size()) : std::string("none")));
        const auto cut = track::check_formula("s +", track::FormulaField::curvature);
        check(cut && cut->message == "unexpected %s where a value was expected" && cut->arguments == std::vector<std::string>{"<eof>"},
              "a value missing told: " + (cut ? track::formula_error_message(*cut) : std::string("none")));
        const auto nil_sum = wild("nil + s");
        check(!nil_sum.ok() && nil_sum.errors().front().message == "arithmetic on %s and %s"
                  && nil_sum.errors().front().arguments == std::vector<std::string>{"nil", "number"},
              "arithmetic on nil told: " + (nil_sum.errors().empty() ? std::string() : track::formula_error_message(nil_sum.errors().front())));
        const auto call = wild("math.foo(s)");
        check(!call.ok() && call.errors().front().message == "%s is called, but it is not a function"
                  && call.errors().front().arguments == std::vector<std::string>{"nil"},
              "a call of no function told: " + (call.errors().empty() ? std::string() : track::formula_error_message(call.errors().front())));
        check(track::formula_error_message({track::FormulaField::cant, std::nullopt, "%s and %s", std::nullopt, {"a", "b"}}) == "a and b",
              "a template filled");
    }
    {
        const auto endless = wild("(function() while true do end end)()");
        check(!endless.ok() && endless.errors().front().message == "the formula ran past its operations limit",
              "a formula that never ends stopped by the operations limit: " + (endless.errors().empty() ? std::string() : endless.errors().front().message));
    }
    check(!wild("math.sin(s * 5000) / 10").ok(), "a curve waving wildly refused");
    {
        // A heavy curvature past the stretch's operations: the curvature
        // blamed, not the cant that ran when they were out.
        track::FormulaText slow;
        slow.length = 300.0;
        slow.curvature = "(function() local x = 0 for i = 1, 200000 do x = x + math.sin(i) end return 1/300 end)()";
        slow.cant = "0";
        const track::FormulaShape late(slow);
        check(!late.ok() && late.errors().front().field == track::FormulaField::curvature
                  && late.errors().front().message.find("too many operations") != std::string::npos,
              "the slow formula blamed: " + (late.errors().empty() ? std::string() : track::formula_error_message(late.errors().front())));
    }
    {
        track::FormulaText t;
        t.length = 0.0;
        check(!track::FormulaShape(t).ok() && track::FormulaShape(t).errors().front().field == track::FormulaField::length, "no length caught");
    }

    // In the route: its connectors and its curve.
    settings.left = false;
    settings.radius = 400.0;
    settings.length = 100.0;
    track::apply_preset(text, track::FormulaPreset::arc, settings);
    const auto shared = track::formula_shape(text);
    check(shared == track::formula_shape(text), "equal formulas share their shape");
    check(track::formula_shape_cached(text) == shared, "a shape made is there at once");
    {
        // Other grades at the ends: the formulas not worked out again, the
        // straight line of grade added exactly.
        auto sloped = text;
        sloped.length += 1.0; // not made yet
        sloped.grade.clear();
        sloped.grade_start = 4.0;
        sloped.grade_end = -6.0;
        check(track::formula_shape_cached(sloped) == nullptr, "a new formula is not there before it is made");
        const auto first = track::formula_shape(sloped);
        auto other = sloped;
        other.grade_start = 10.0;
        other.grade_end = 2.0;
        const auto second = track::formula_shape_cached(other);
        check(second != nullptr && second != first, "other grades at the ends share the formulas worked out");
        if (second) {
            const double length = second->length();
            const auto end = second->end();
            const auto plan = first->end();
            check(std::abs(end.height - length * (10.0 + 2.0) / 2000.0) < 1e-9 && std::abs(end.grade - 0.002) < 1e-12
                      && std::abs(second->at(length / 2).grade - 0.006) < 1e-12 && glm::length(end.position - plan.position) < 1e-12,
                  "the grade's straight line exact on the shared plan");
            check(std::abs(first->end().height - length * (4.0 - 6.0) / 2000.0) < 1e-9, "and on the first one");
            const auto spans = second->spans();
            check(!spans.empty() && std::abs(spans.front().grade[0] - 0.010) < 1e-12, "its steps' grades with the line");
        }
    }
    scene::Scene scene;
    auto& object = scene.create("formula");
    object.transform().position = {1000.0, 5.0, 2000.0};
    object.transform().rotation = glm::angleAxis(static_cast<float>(std::numbers::pi / 2), glm::vec3(0, 1, 0)); // heading east
    auto& formula = object.add<track::TrackFormula>();
    track::set_formula_text(formula, text);
    const auto ends = track::formula_connectors(*shared, object.transform());
    check(glm::length(ends[0].position - object.transform().position) < 1e-6, "the start at the object's origin");
    check(std::abs(track::wrap_angle(ends[0].heading + std::numbers::pi / 2)) < 1e-6, "the start faces back west");
    check(std::abs(track::wrap_angle(ends[1].heading - (std::numbers::pi / 2 + 100.0 / 400.0))) < 1e-6, "the end turned right by 100/400");
    check(std::abs(ends[1].curvature - 1.0 / 400.0) < 1e-12 && std::abs(ends[0].curvature + 1.0 / 400.0) < 1e-12, "the ends' curvature going out");
    check(track::object_connectors(object, {}).size() == 2, "a formula has two connectors in the network");
    const auto curve = track::formula_curve(*shared, object.transform());
    check(curve.samples.size() >= 100 && curve.samples.back().roll > 0.0f, "its curve: sampled, rolled to the left on a right curve");
    // An arc's end against a straight going on: the curvature jumps there.
    track::Connector straight_on{ends[1].position, track::wrap_angle(ends[1].heading + std::numbers::pi), 0.0, 0.0, 0.0};
    const auto fit = track::joint_fit(ends[1], straight_on);
    check(fit.gap < 1e-9 && fit.kink < 1e-9 && std::abs(fit.curvature - 1.0 / 400.0) < 1e-12 && std::abs(fit.cant - 100.0) < 1e-9,
          "the joint's curvature and cant jump");
}

} // namespace

// The checks (part 5): each kind where it is, none where the track is
// right; the limits by the track's use, and changed.
void checks() {
    const auto straight = std::make_shared<const track::TrackPieceDefinition>(straight_piece(10.0f));
    const auto turnout = std::make_shared<const track::TrackPieceDefinition>(turnout_piece());
    const track::PieceSource pieces = [&](const track::TrackPiece& p) -> std::shared_ptr<const track::TrackPieceDefinition> {
        if (p.msts_shape == 1u) return straight;
        if (p.msts_shape == 7u) return turnout;
        return nullptr;
    };
    const glm::dvec3 up(0.0, 1.0, 0.0);
    scene::Scene s;
    // A curve of 100 m (under the main tracks' 300) with no transitions.
    auto& curve = s.create("curve");
    curve.add<track::TrackAlignment>().points = {{{0.0, 0.0}}, {{0.0, 200.0}, 100.0}, {{150.0, 350.0}}};
    // A straight across its first leg at 100 m.
    auto& across = s.create("across");
    across.add<track::TrackAlignment>().points = {{{-50.0, 100.0}}, {{50.0, 100.0}}};
    // Two pieces 0.2 m apart, not joined.
    const auto piece = [&](const char* name, const glm::dvec3& at, const std::uint32_t shape, const double heading = 0.0) -> scene::Object& {
        auto& o = s.create(name);
        o.transform().position = at;
        o.transform().rotation = glm::angleAxis(heading, up);
        o.add<track::TrackPiece>().msts_shape = shape;
        return o;
    };
    piece("apart 1", {300.0, 0.0, 0.0}, 1);
    piece("apart 2", {300.0, 0.0, 10.2}, 1);
    // Two joined both ways, two one way.
    auto& j1 = piece("joined 1", {400.0, 0.0, 0.0}, 1);
    auto& j2 = piece("joined 2", {400.0, 0.0, 10.0}, 1);
    track::join(j1, 1, j2, 0);
    auto& w1 = piece("one way 1", {500.0, 0.0, 0.0}, 1);
    auto& w2 = piece("one way 2", {500.0, 0.0, 10.0}, 1);
    track::join(w1, 1, w2, 0);
    w2.get<track::TrackPiece>()->joints[0] = {};
    // A turnout, a straight on its diverging heel: no jump told there.
    auto& points = piece("turnout", {600.0, 0.0, 0.0}, 7);
    const auto heel = track::piece_connectors(*turnout, points.transform().position, glm::dquat(points.transform().rotation));
    std::uint32_t diverging = 1;
    for (std::uint32_t i = 1; i < heel.size(); ++i)
        if (std::abs(heel[i].heading) > std::abs(heel[diverging].heading)) diverging = i;
    auto& after = piece("after the heel", heel[diverging].position, 1, heel[diverging].heading);
    track::join(points, diverging, after, 0);
    // A station track on 5 per mille (the station's limit 2.5), a main one
    // beside it (30).
    auto& station = s.create("station");
    station.transform().position = {700.0, 0.0, 0.0};
    auto& station_alignment = station.add<track::TrackAlignment>();
    station_alignment.points = {{{0.0, 0.0}}, {{0.0, 100.0}}};
    station_alignment.profile = {{0.0, 0.0, 0.0}, {100.0, 0.5, 0.0}};
    station_alignment.use = track::TrackUse::station;
    auto& main_line = s.create("main");
    main_line.transform().position = {720.0, 0.0, 0.0};
    auto& main_alignment = main_line.add<track::TrackAlignment>();
    main_alignment.points = station_alignment.points;
    main_alignment.profile = station_alignment.profile;
    // A curve of 400 m (over the main tracks' 300) with 20 m transitions
    // and 150 mm of cant: 7.5 mm a metre run out (over 3), no jump.
    auto& canted = s.create("canted");
    canted.transform().position = {800.0, 0.0, 0.0};
    canted.add<track::TrackAlignment>().points = {{{0.0, 0.0}}, {{0.0, 200.0}, 400.0, 20.0, 20.0, 150.0f}, {{150.0, 350.0}}};
    // The converter's note, and a piece the library has not.
    auto& noted = s.create("noted");
    noted.transform().position = {1000.0, 0.0, 0.0};
    noted.add<track::TrackAlignment>().points = {{{0.0, 0.0}}, {{0.0, 10.0}}};
    auto& note = noted.add<track::TrackConversionNote>();
    note.kind = track::ConversionNoteKind::off_object;
    note.tdb_node = 42;
    note.uid = 7;
    note.distance = 0.83;
    piece("unknown", {1100.0, 0.0, 0.0}, 99);
    // Converted from MSTS: 5 mm apart the sections' imprecision (a
    // warning), 0.3 m apart a break (an error).
    auto& m1 = piece("msts 1", {1200.0, 0.0, 0.0}, 1);
    auto& m2 = piece("msts 2", {1200.0, 0.0, 10.005}, 1);
    auto& m3 = piece("msts 3", {1300.0, 0.0, 0.0}, 1);
    auto& m4 = piece("msts 4", {1300.0, 0.0, 10.3}, 1);
    for (auto* o : {&m1, &m2, &m3, &m4}) o->add<scene::MstsLink>();
    track::join(m1, 1, m2, 0);
    track::join(m3, 1, m4, 0);

    const auto checked = track::check_track(s, pieces, {});
    std::string all;
    for (const auto& issue : checked.issues) all += std::string(track::track_issue_kind_key(issue.kind)) + ": " + track::track_issue_message(issue) + "\n";
    const auto about = [&](const track::TrackIssueKind kind, const std::string& text, const scene::Object* object = nullptr) {
        return static_cast<std::size_t>(std::count_if(checked.issues.begin(), checked.issues.end(), [&](const track::TrackIssue& i) {
            return i.kind == kind && track::track_issue_message(i).find(text) != std::string::npos
                   && (!object || std::find(i.objects.begin(), i.objects.end(), object->id()) != i.objects.end());
        }));
    };
    using K = track::TrackIssueKind;
    check(about(K::limits, "radius 100.0 m, under the main tracks' 300 m", &curve) == 1, "the curve's radius under the main tracks' limit");
    check(track::track_issue_warning(K::limits) && track::track_issue_warning(K::free_end) && !track::track_issue_warning(K::joint)
              && !track::track_issue_warning(K::crossing),
          "a radius under the limit a warning, a joint apart an error");
    check(about(K::curvature_jump, "a curve of 100 m: no transition curve", &curve) == 2, "a jump onto the curve and off it");
    check(about(K::crossing, "two tracks cross with no diamond", &across) == 1, "the straight crossing the curve's leg");
    check(about(K::free_end, "two free ends 0.200 m apart are not joined") == 1, "two free ends near each other, told once");
    check(about(K::joint, "one way only", &w1) == 1, "a joint one way only");
    check(about(K::joint, "", &j1) == 0 && about(K::free_end, "", &j1) == 1, "a joint both ways: no joint issue, its other end free");
    check(about(K::curvature_jump, "", &after) == 0, "no jump told at a turnout's heel");
    const auto sharp = track::check_track(s, pieces, {.min_radius_main = 1000.0});
    check(std::none_of(sharp.issues.begin(), sharp.issues.end(),
                       [&](const track::TrackIssue& i) {
                           return i.kind == K::limits && std::find(i.objects.begin(), i.objects.end(), points.id()) != i.objects.end();
                       }),
          "a turnout's diverging curve not held to the line's radius");
    check(about(K::limits, "grade 5.00 per mille, over the station tracks' 1.5", &station) == 1, "the station track's grade");
    check(about(K::msts_joint, "a joint 5.0 mm apart, bent 0.000 degrees: the MSTS sections' imprecision", &m1) == 1
              && track::track_issue_warning(K::msts_joint),
          "converted pieces 5 mm apart: the MSTS sections' imprecision, a warning");
    check(about(K::joint, "a joint 300.0 mm apart", &m3) == 1, "converted pieces 0.3 m apart: a break, an error");
    check(about(K::limits, "grade", &main_line) == 0, "the main track's grade within its limit");
    check(about(K::limits, "the cant runs out at 7.50 mm per metre", &canted) == 1, "the cant run out too steeply");
    check(about(K::curvature_jump, "", &canted) == 0 && about(K::cant_jump, "", &canted) == 0 && about(K::limits, "radius", &canted) == 0,
          "a curve with transitions: no jumps, its radius within");
    check(about(K::converted, "node 42) lie 0.83 m off their track object's paths (UiD 7)", &noted) == 1, "the converter's note");
    check(about(K::shape, "track shape 99 is not in the library") == 1, "a piece the library has not");
    // The free ends: 2 of each alignment (6 of them), 2 of the pieces apart,
    // 2 of the joined, 3 of the one-way pair, 3 of the turnout and its
    // heel, 2 of each converted pair.
    check(about(K::free_end, "a free end") == 26, "26 free ends: " + std::to_string(about(K::free_end, "a free end")));
    check(checked.issues.size() == 11 + 27, "no more than these: " + std::to_string(checked.issues.size()) + "\n" + all);
    check(std::is_sorted(checked.issues.begin(), checked.issues.end(), [](const track::TrackIssue& a, const track::TrackIssue& b) { return a.kind < b.kind; }),
          "by kind");
    // The limits changed: the curve's radius within, the station's grade too.
    const auto eased = track::check_track(s, pieces, {.min_radius_main = 90.0, .max_grade_station = 6.0, .max_cant_ramp = 8.0});
    const auto any = [&](const track::TrackCheck& c, const K kind) {
        return std::any_of(c.issues.begin(), c.issues.end(), [&](const track::TrackIssue& i) { return i.kind == kind; });
    };
    check(!any(eased, K::limits), "the limits eased: none past them");
    // A line's track named where it is: track 2's radius.
    {
        scene::Scene l;
        auto& o = l.create("line");
        auto& axis = o.add<track::TrackAlignment>();
        axis.points = {{{0.0, 0.0}}, {{0.0, 300.0}, 160.0, 40.0, 40.0}, {{300.0, 600.0}}};
        auto& bundle = o.add<track::TrackBundle>();
        bundle.axis = track::BundleAxis::track_1;
        bundle.tracks.resize(2);
        bundle.tracks[1].use = track::TrackUse::station;
        const auto line = track::check_track(l, pieces, {.min_radius_main = 150.0, .min_radius_station = 200.0});
        std::string found;
        for (const auto& issue : line.issues) found += track::track_issue_message(issue) + "; ";
        check(found.find("track 2: radius 155.9 m, under the station tracks' 200 m") != std::string::npos
                  && found.find("track 1: radius") == std::string::npos,
              "a line's station track under its limit, named: " + found);
        // Without transitions: each track's two jumps told once each.
        axis.points[1].transition_in = axis.points[1].transition_out = 0.0;
        const auto jumps = track::check_track(l, pieces, {.min_radius_main = 150.0, .min_radius_station = 150.0});
        const auto told = std::count_if(jumps.issues.begin(), jumps.issues.end(),
                                         [](const track::TrackIssue& i) { return i.kind == track::TrackIssueKind::curvature_jump; });
        check(told == 4, "a line's two tracks, two jumps each: " + std::to_string(told));
    }
}

int main() {
    clothoids();
    alignments();
    profiles();
    pieces();
    scene_files();
    magnet();
    drawing();
    formulas();
    bundles();
    checks();
    labels_in_russian();
    std::cout << (failures ? "FAILED" : "track model: all checks passed") << '\n';
    return failures ? 1 : 0;
}
