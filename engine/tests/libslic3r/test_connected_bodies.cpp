#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/ConnectedBodies.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/libslic3r.h"

#include <cstddef>
#include <utility>
#include <vector>

using namespace Slic3r;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

ExPolygon rectangle(double x, double width) { return ExPolygon(Polygon::new_scale({ { x, 0. }, { x + width, 0. }, { x + width, 10. }, { x, 10. } })); }

}

TEST_CASE("Islands overlapping their neighbors' make one body", "[ConnectedBodies]")
{
    const ExPolygons apart  = { rectangle(0., 10.), rectangle(20., 10.) };
    const ExPolygons bridge = { rectangle(0., 30.) };
    const ExPolygons left   = { rectangle(0., 10.) };
    const ExPolygons right  = { rectangle(20., 10.) };
    size_t           count  = 0;

    const std::vector<std::vector<size_t>> stacked = connected_bodies({ &apart, &apart }, count);
    CHECK(count == 2);
    CHECK(stacked[1][0] == stacked[0][0]);
    CHECK(stacked[1][1] == stacked[0][1]);

    connected_bodies({ &apart, &bridge, &apart }, count);
    CHECK(count == 1);

    connected_bodies({ &left, &right }, count);
    CHECK(count == 2);
}

TEST_CASE("The island locator tests the outlines only where boxes overlap", "[ConnectedBodies]")
{
    const auto square = [](double from, double to) {
        return Polygon::new_scale({ { from, from }, { to, from }, { to, to }, { from, to } });
    };
    Polygon hole = square(5., 25.);
    hole.make_clockwise();
    ExPolygon ring(square(0., 30.));
    ring.holes.emplace_back(hole);
    ExPolygon alone(square(40., 50.));
    const ExPolygons    islands = { ring, ExPolygon(square(10., 20.)), alone };
    const IslandLocator locator(islands, scaled<coord_t>(1.));
    const auto          at = [](double x, double y) { return Point::new_scale(x, y); };

    CHECK(locator.find(at(2., 2.)).first == 0);
    CHECK(locator.find(at(15., 15.)).first == 1);
    CHECK(locator.find(at(7., 15.)).first == 0);
    CHECK(locator.find(at(9.5, 15.)).first == 1);
    CHECK(locator.find(at(50.5, 45.)).first == 2);
    const auto [nearest, distance] = locator.find(at(50.5, 45.), true);
    CHECK(nearest == 2);
    CHECK_THAT(distance, WithinRel(sqr(scaled<double>(0.5)), 1e-6));
    CHECK_FALSE(locator.holds(2, at(50.5, 45.), true));
    CHECK(locator.holds(2, at(50.5, 45.)));
    CHECK_FALSE(locator.holds(1, at(7., 15.)));
    CHECK(locator.find(at(35., 45.)).first == -1);
}
