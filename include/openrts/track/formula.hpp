// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The section generator (docs/editor.md stage 4, TrackFormula): a stretch
// whose curvature, cant and grade are formulas of the distance s along it.
//
// - The formulas are one-line Luau expressions of s and L with `math`, run
//   in the script module's sandbox under the formulas' budget of
//   operations (the same on every computer). A mistake is told
//   with its column (the parser's), a name other than s, L and math too; a
//   value that is not a number, infinite or wild (a radius under 1 m) is
//   told with the s where it came.
// - The geometry: the heading is the integral of the curvature, the plan
//   the integral of (sin, cos) of it, the heights the integral of the
//   grade: steps of at most 0.5 m, each halved where the curvature is not
//   a parabola over it to 1e-7 of a turn, within a millimetre over
//   kilometres (the tests check it against the alignment's clothoid).
// - Presets fill the formulas in: a straight, an arc, a clothoid, Bloss's
//   and the sine transition, a whole curve of transition, arc and
//   transition; cant run out in a straight line or an S.
// - "To alignment": a stretch whose curvature is straights, arcs and
//   clothoids from straight to arc becomes an alignment's points, checked
//   against the formula within a millimetre.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec2.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/model.hpp>

namespace openrts::track {

// A formula's fields apart from its joints: the tool's draft, the shapes'
// cache's key (TrackFormula holds the same, components.hpp).
struct FormulaText {
    double length = 100.0;
    bool by_radius = false;
    std::string curvature = "0";
    std::string cant = "0";
    std::string grade;
    double grade_start = 0.0; // per mille
    double grade_end = 0.0;
    std::string preset;
    bool operator==(const FormulaText&) const = default;
};
[[nodiscard]] FormulaText formula_text(const TrackFormula& formula);
void set_formula_text(TrackFormula& formula, const FormulaText& text);

// Which formula a mistake is in.
enum class FormulaField : std::uint8_t { length, curvature, cant, grade };
[[nodiscard]] const char* formula_field_key(FormulaField field) noexcept;

// A mistake. `message` is English and may hold "%s" for `arguments` in
// order: the interface translates the template (tr()) and puts them in;
// Luau's commonest messages come so, the rest as they are.
struct FormulaError {
    FormulaField field = FormulaField::curvature;
    std::optional<std::size_t> column; // 1-based in the formula's text
    std::string message;
    std::optional<double> at;          // the s it came at
    std::vector<std::string> arguments;
};
// Its message with its arguments put in (English).
[[nodiscard]] std::string formula_error_message(const FormulaError& error);

// One formula's text checked alone: none, or its first mistake (with its
// column when the parser has one).
[[nodiscard]] std::optional<FormulaError> check_formula(std::string_view text, FormulaField field);

// A pose along the stretch in its object's space: the plan (x, z), the
// heading (radians, right positive as the rest of the track), the height
// above the origin, the grade (rise per metre), the cant (mm), the
// curvature (1/m, right positive).
struct FormulaPose {
    glm::dvec2 position{0.0};
    double heading = 0.0;
    double height = 0.0;
    double grade = 0.0;
    double cant = 0.0;
    double curvature = 0.0;
};

// A step of the integration: where it starts, its length, the curvature
// (1/m, right positive) and the grade (rise per metre) at its start,
// middle and end.
struct FormulaSpan {
    double s = 0.0, h = 0.0;
    std::array<double, 3> k{}, grade{};
};

// The integrated formulas (formula.cpp), shared by the shapes that differ
// only in the grades at their ends.
struct FormulaCore;

class FormulaShape {
public:
    // Its formulas run and integrated now; errors() not empty: no geometry.
    explicit FormulaShape(const FormulaText& formula);
    // Of a core made already, with the grades at its ends (per mille; used
    // when its grade has no formula).
    FormulaShape(std::shared_ptr<const FormulaCore> core, double grade_start, double grade_end);
    [[nodiscard]] bool ok() const noexcept;
    [[nodiscard]] const std::vector<FormulaError>& errors() const noexcept;
    [[nodiscard]] double length() const noexcept;
    // At s (clamped to 0..length).
    [[nodiscard]] FormulaPose at(double s) const;
    [[nodiscard]] FormulaPose end() const { return at(length()); }
    // How many steps the integration took (the tests; the window).
    [[nodiscard]] std::size_t steps() const noexcept;
    [[nodiscard]] std::vector<FormulaSpan> spans() const;
    // Where the steps were halved short (jumps): sampled there too.
    [[nodiscard]] std::vector<double> breaks() const;
    // Where it runs straight, its cant rolls to its sharpest curve's side
    // (+1 right, -1 left, 0 none).
    [[nodiscard]] int straight_side() const noexcept;

private:
    std::shared_ptr<const FormulaCore> core_;
    double g0_ = 0.0, g1_ = 0.0; // rise per metre at the ends
    [[nodiscard]] double linear_grade(double s) const noexcept;
};

// The shape of a formula, made once for the same fields (a cache shared by
// the editor's world, its tools and the network; thread-safe); its
// formulas are worked out once for any grades at its ends.
[[nodiscard]] std::shared_ptr<const FormulaShape> formula_shape(const FormulaText& formula);
// Only when made already (or its formulas are): nullptr else, at once (the
// window works new formulas out in the background).
[[nodiscard]] std::shared_ptr<const FormulaShape> formula_shape_cached(const FormulaText& formula);
[[nodiscard]] std::shared_ptr<const FormulaShape> formula_shape(const TrackFormula& formula);

// In the route through the object's Transform (its position moves it, its
// rotation turns it).
[[nodiscard]] TrackPose formula_pose(const FormulaShape& shape, const scene::Transform& transform, double s);
// Its start (connector 0) and end (1), as an alignment's.
[[nodiscard]] std::array<Connector, 2> formula_connectors(const FormulaShape& shape, const scene::Transform& transform);
// Its centre line for the game (as alignment_curve).
[[nodiscard]] formats::TrackCurve formula_curve(const FormulaShape& shape, const scene::Transform& transform, double step = 1.0);

// The presets. Their numbers: the curve's radius (m), the transitions'
// length (m), the cant (mm), the stretch's length (m), left or right.
enum class FormulaPreset : std::uint8_t {
    straight,
    arc,
    clothoid,      // curvature from 0 to the radius's, linear in s
    bloss,         // Bloss's transition: 3t^2 - 2t^3
    sine,          // the sine transition: t - sin(2 pi t) / (2 pi)
    whole_curve,   // a transition, the arc, a transition
    cant_linear,   // the cant run out in a straight line
    cant_s,        // the cant run out along an S (3t^2 - 2t^3)
};
inline constexpr std::size_t formula_preset_count = 8;
[[nodiscard]] const char* formula_preset_key(FormulaPreset preset) noexcept;
[[nodiscard]] const char* formula_preset_name(FormulaPreset preset) noexcept; // English, for tr()
[[nodiscard]] std::optional<FormulaPreset> formula_preset_of(std::string_view key) noexcept;

struct PresetSettings {
    double radius = 300.0;
    double transition = 60.0;
    double cant = 100.0;
    double length = 200.0;
    bool left = false;
};
// The formulas filled in (the cant presets change only the cant; the
// curves' the curvature, the length and, for the whole curve, the cant).
void apply_preset(FormulaText& formula, FormulaPreset preset, const PresetSettings& settings);

// To an alignment: its points and profile in the same object's space, or
// why not (English).
struct FormulaAlignment {
    std::vector<AlignmentPoint> points;
    std::vector<ProfilePoint> profile;
    double deviation = 0.0; // m, the largest from the formula's line
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
[[nodiscard]] FormulaAlignment formula_to_alignment(const FormulaShape& shape);

} // namespace openrts::track
