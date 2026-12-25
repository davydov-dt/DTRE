// The grass's blockers (renderer::GrassBlockers, docs/grass.md): which
// points a box covers, and the sums the grass compares to grow again only
// where the boxes changed (a model loaded near the eye).
#include <iostream>
#include <string>

#include <openrts/renderer/grass_blockers.hpp>

namespace {

using openrts::renderer::GrassBlockers;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cout << "FAIL: " << what << '\n';
    }
}

} // namespace

int main() {
    // A platform 20 x 4 m along x at (100, 50), a shed 6 x 6 m turned 45 degrees at (300, -40).
    GrassBlockers a;
    a.add(100.0, 50.0, 1.0, 0.0, 10.0, 2.0);
    a.add(300.0, -40.0, 0.70710678, 0.70710678, 3.0, 3.0);
    check(a.covers(105.0, 51.0), "a point on the platform");
    check(!a.covers(105.0, 55.0), "a point beside the platform");
    check(a.covers(300.0, -36.0), "a point in the turned shed's corner");
    check(!a.covers(304.5, -40.0, 0.0), "a point past the turned shed's side");

    // The same boxes in the other order: the same sums.
    GrassBlockers b;
    b.add(300.0, -40.0, 0.70710678, 0.70710678, 3.0, 3.0);
    b.add(100.0, 50.0, 1.0, 0.0, 10.0, 2.0);
    check(a.area_sum(96.0, 48.0, 100.0, 52.0) == b.area_sum(96.0, 48.0, 100.0, 52.0), "the order of the boxes does not count");
    check(a.area_sum(296.0, -44.0, 300.0, -40.0) == b.area_sum(296.0, -44.0, 300.0, -40.0), "the shed's cell, either order");

    // A box added at (500, 500): its cells' sums change, the platform's do not.
    GrassBlockers c = a;
    c.add(500.0, 500.0, 1.0, 0.0, 2.0, 2.0);
    check(c.area_sum(500.0, 500.0, 504.0, 504.0) != a.area_sum(500.0, 500.0, 504.0, 504.0), "the new box's cell changed");
    check(c.area_sum(96.0, 48.0, 100.0, 52.0) == a.area_sum(96.0, 48.0, 100.0, 52.0), "the platform's cell did not");
    check(a.area_sum(500.0, 500.0, 504.0, 504.0) == 0, "no boxes: zero");

    // A box moved 5 cm: its cells change.
    GrassBlockers d;
    d.add(100.05, 50.0, 1.0, 0.0, 10.0, 2.0);
    d.add(300.0, -40.0, 0.70710678, 0.70710678, 3.0, 3.0);
    check(d.area_sum(96.0, 48.0, 100.0, 52.0) != a.area_sum(96.0, 48.0, 100.0, 52.0), "a moved box changes its cell");

    // A cell of the grass (4 m) inside one of the blockers' (16 m) and one across two of them.
    check(a.area_sum(100.0, 48.0, 104.0, 52.0) == a.area_sum(96.0, 48.0, 100.0, 52.0), "two grass cells in one blockers' cell");
    check(a.area_sum(94.0, 48.0, 98.0, 52.0) != 0, "a rectangle across two blockers' cells");

    if (failures == 0) std::cout << "grass blockers: ok\n";
    return failures == 0 ? 0 : 1;
}
