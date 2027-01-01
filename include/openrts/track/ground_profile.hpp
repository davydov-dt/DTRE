// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A track's profile along the ground (docs/editor.md stage 5, part 8): as
// near the ground as grades no steeper than a limit let it, the cuttings
// as deep as the embankments are high; runs of one grade with vertical
// curves between them.

#include <functional>
#include <optional>
#include <vector>

#include <openrts/track/components.hpp>

namespace openrts::track {

struct GroundProfileSettings {
    double max_grade = 0.010;        // rise over run
    double vertical_radius = 5000.0; // m, where the grade changes (less where short)
    double step = 10.0;              // m between the ground's heights taken
    double smooth = 50.0;            // m each way: humps shorter than this do not make a grade of their own
    double run = 100.0;              // m: the shortest run of one grade (a short track's: two of them)
    double tolerance = 0.3;          // m: a run goes on while it is this near the next one's height
};

// An end of the profile: its height, and the grade the track there has (a
// connector's, along the chainage), kept near it.
struct ProfileEnd {
    double height = 0.0;
    std::optional<double> grade;
};

struct GroundProfile {
    std::vector<ProfilePoint> points; // heights from the start's
    double steepest = 0.0;            // the steepest grade (rise over run)
    double cut = 0.0, fill = 0.0;     // m: the deepest under the ground, the highest over it
    bool over_limit = false;          // the ends' heights are too far apart for the limit
    [[nodiscard]] bool ok() const noexcept { return points.size() >= 2; }
};

// `ground`: its height at a chainage, nothing where there is none (what is
// beside it goes on there); none anywhere: not ok.
[[nodiscard]] GroundProfile ground_profile(double length, const std::function<std::optional<double>(double chainage)>& ground, const ProfileEnd& start,
                                           const ProfileEnd& end, const GroundProfileSettings& settings);

// The vertical curves' radii of a profile's inner points: `radius`, less
// where the runs beside them are short.
void fit_vertical_curves(std::vector<ProfilePoint>& points, double radius);

} // namespace openrts::track
