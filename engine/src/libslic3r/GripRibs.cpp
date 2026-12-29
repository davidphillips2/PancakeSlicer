#include "GripRibs.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace Slic3r {

namespace {

struct Pocket
{
    Point               center;
    size_t              first;
    double              nut;
    std::vector<double> radii;
    bool                occupied = false;

    size_t last() const { return first + radii.size() - 1; }
    bool   continues(const Point &at, double radius, double nut_size, double previous) const
    {
        return nut == nut_size && (center - at).cast<double>().norm() < scale_(0.03) && std::abs(radius - previous) < scale_(0.02);
    }
};

constexpr double Wider     = 0.2;
constexpr double RibHeight = 0.3;
constexpr double RibWidth  = 1.5;
constexpr double LeadIn    = 1.;
constexpr double MinDepth  = 1.;
constexpr double MinAcross = 2.9;
constexpr double MaxAcross = 36.;
constexpr double SmallStep = 9.;
constexpr double Shallow   = 0.45;
constexpr double MaxBlind  = 20.;
constexpr double MinWall   = 0.8;
constexpr double Nuts[]    = { 4., 5., 5.5, 7., 8., 10., 13. };

Polygon corners(const Polygon &hole)
{
    Polygon    out  = hole;
    const auto flat = [](const Point &a, const Point &b, const Point &c) { return Line::distance_to(b, a, c) < scale_(0.02); };
    for (size_t i = 0; out.size() > 3 && i < out.size();)
        if (flat(out.points[(i + out.size() - 1) % out.size()], out.points[i], out.points[(i + 1) % out.size()]))
            out.points.erase(out.points.begin() + i);
        else
            ++i;
    return out;
}

bool is_nut(const Polygon &hole, Point &center, double &radius, double &nut)
{
    if (hole.size() > 24)
        return false;
    const Polygon hexagon = corners(hole);
    if (hexagon.size() != 6)
        return false;
    center          = hexagon.centroid();
    double farthest = 0.;
    radius          = std::numeric_limits<double>::max();
    for (const Line &edge : hexagon.lines()) {
        const double gap = edge.distance_to(center);
        radius   = std::min(radius, gap);
        farthest = std::max(farthest, gap);
        if (std::abs(edge.length() - 2. * gap / std::sqrt(3.)) > scale_(0.15))
            return false;
    }
    if (farthest - radius > scale_(0.05))
        return false;
    double closest = 0.6;
    for (double size : Nuts)
        if (const double room = unscale<double>(2. * radius) - size; room > -0.15 && std::abs(room) < closest) {
            nut     = size;
            closest = std::abs(room);
        }
    return nut > 0.;
}

bool is_round(const Polygon &hole, Point &center, double &radius)
{
    if (hole.size() < 12)
        return false;
    center         = hole.centroid();
    double nearest = std::numeric_limits<double>::max();
    radius         = 0.;
    for (const Line &edge : hole.lines()) {
        nearest = std::min(nearest, edge.distance_to(center));
        radius  = std::max(radius, (edge.a - center).cast<double>().norm());
    }
    return nearest > 0.96 * radius && 2. * radius > scale_(MinAcross) && 2. * radius < scale_(MaxAcross);
}

bool is_pocket(const Polygon &hole, Point &center, double &radius, double &nut)
{
    nut = 0.;
    return is_round(hole, center, radius) || is_nut(hole, center, radius, nut);
}

double covered(const PrintObject &object, const Pocket &pocket, double radius, size_t layer)
{
    if (layer >= object.layer_count())
        return 0.;
    Polygon mouth = make_circle(0.98 * radius, scale_(0.01));
    mouth.translate(pocket.center);
    return area(intersection_ex(Polygons{ mouth }, object.get_layer(int(layer))->lslices)) / mouth.area();
}

bool has_room(const PrintObject &object, const Pocket &pocket)
{
    for (size_t k = pocket.first; k <= pocket.last(); ++k) {
        const double radius = pocket.radii[k - pocket.first] * (pocket.nut > 0. ? 2. / std::sqrt(3.) : 1.);
        Polygon      wall   = make_circle(radius + scale_(Wider + MinWall), scale_(0.01));
        Polygon      hole   = make_circle(radius + scale_(0.05), scale_(0.01));
        wall.translate(pocket.center);
        hole.translate(pocket.center);
        if (!diff_ex(diff_ex(Polygons{ wall }, Polygons{ hole }), object.get_layer(int(k))->lslices).empty())
            return false;
    }
    return true;
}

double spare_room(const Pocket &pocket, double across, double depth)
{
    if (pocket.nut > 0.)
        return across - pocket.nut;
    for (double inch : { 3.175, 6.35, 9.525, 12.7, 15.875, 19.05 })
        if (std::abs(across - inch) < 0.03)
            return 0.;
    const double room = across - std::floor(across + 0.01);
    return room < 0.55 && depth < 0.7 * across ? std::max(room, 0.) : 0.;
}

double opened(double radius, double spare)
{
    return std::max(radius, radius + scale_(Wider - 0.5 * spare));
}

double bump(double radius, double spare, double rise, double t)
{
    const double height = opened(radius, spare) - radius + scale_(0.5 * spare + RibHeight - Wider);
    return 0.5 * rise * height * (1. + std::cos(PI * t));
}

Polygon ribbed(const Point &center, double radius, double spare, double rise)
{
    const double across = unscale<double>(2. * radius);
    const int    ribs   = 3 + int(across / 15.);
    const double pitch  = 2. * PI / ribs;
    const double half   = RibWidth / across;
    Polygon      out;
    auto         add = [&](double angle, double reach) {
        out.points.emplace_back(center + Point(reach * std::cos(angle), reach * std::sin(angle)));
    };
    const double open  = opened(radius, spare);
    const int    plain = std::max(4, int(std::ceil((pitch - 2. * half) * std::sqrt(across / 0.04))));
    for (int rib = ribs; rib > 0; --rib) {
        const double at = PI / 2. + rib * pitch;
        for (int i = 0; i < 12; ++i) {
            const double t = 1. - i / 6.;
            add(at + t * half, open - bump(radius, spare, rise, t));
        }
        for (int i = 0; i < plain; ++i)
            add(at - half - i * (pitch - 2. * half) / plain, open);
    }
    return out;
}

Polygon ribbed_nut(const Polygon &hole, const Point &center, double radius, double spare, double rise)
{
    Polygon out = corners(hole);
    for (Point &corner : out.points)
        corner = center + ((corner - center).cast<double>() * (opened(radius, spare) / radius)).cast<coord_t>();
    Polygon ribs;
    for (size_t i = 0; i < 6; ++i) {
        const Vec2d a = out.points[i].cast<double>(), b = out.points[(i + 1) % 6].cast<double>();
        ribs.points.emplace_back(out.points[i]);
        if (i % 2)
            continue;
        const Vec2d middle = 0.5 * (a + b), along = (b - a).normalized(), inward = (center.cast<double>() - middle).normalized();
        for (int k = 0; k <= 12; ++k) {
            const double t = k / 6. - 1.;
            ribs.points.emplace_back((middle + along * (t * scale_(0.5 * RibWidth)) + inward * bump(radius, spare, rise, t)).cast<coord_t>());
        }
    }
    return ribs;
}

bool wants_ribs(const PrintRegion &region)
{
    return region.config().grip_ribs.value;
}

} // namespace

void add_grip_ribs(PrintObject &object)
{
    bool wanted = false;
    for (size_t i = 0; i < object.num_printing_regions(); ++i)
        wanted |= wants_ribs(object.printing_region(i));
    if (!wanted)
        return;
    std::vector<Pocket> pockets;
    for (size_t k = 0; k < object.layer_count(); ++k) {
        const ExPolygons &islands = object.get_layer(int(k))->lslices;
        for (const ExPolygon &island : islands)
            for (const Polygon &hole : island.holes) {
                Point  center;
                double radius, nut;
                if (!is_pocket(hole, center, radius, nut))
                    continue;
                auto below = std::find_if(pockets.begin(), pockets.end(), [&](const Pocket &p) {
                    return p.last() + 1 == k && p.continues(center, radius, nut, p.radii.back());
                });
                if (below == pockets.end())
                    below = pockets.insert(pockets.end(), Pocket{ center, k, nut, { radius } });
                else
                    below->radii.push_back(radius);
                below->occupied |= std::any_of(islands.begin(), islands.end(), [&](const ExPolygon &other) {
                    const Point &inside = other.contour.points.front();
                    return &other != &island && (inside - center).cast<double>().norm() < 1.2 * radius && hole.contains(inside);
                });
            }
    }
    for (const Pocket &pocket : pockets) {
        const Layer &lowest = *object.get_layer(int(pocket.first)), &highest = *object.get_layer(int(pocket.last()));
        const double floor  = lowest.print_z - lowest.height;
        const double depth  = highest.print_z - floor;
        const double across = unscale<double>(2. * pocket.radii.front());
        if (depth < MinDepth || depth > 1.2 * across)
            continue;
        const double under = pocket.first == 0 ? 0. : covered(object, pocket, pocket.radii.front(), pocket.first - 1);
        const double over  = covered(object, pocket, pocket.radii.back(), pocket.last() + 1);
        const double shelf = std::max(under, over);
        const bool   blind = shelf > 0.95;
        const bool   seat  = blind ? pocket.nut == 0. && across < MaxBlind : shelf > 0.1 && (pocket.nut > 0. || across > SmallStep || depth < Shallow * across);
        if (!seat || pocket.occupied || std::min(under, over) > 0.02 || !has_room(object, pocket))
            continue;
        const double spare = spare_room(pocket, across, depth);
        const double lead  = std::min(LeadIn, 0.4 * depth);
        for (size_t k = pocket.first; k <= pocket.last(); ++k) {
            Layer       &layer = *object.get_layer(int(k));
            const double up    = layer.print_z - 0.5 * layer.height - floor;
            const double here  = pocket.radii[k - pocket.first];
            const double rise  = std::min(1., (under > over ? depth - up : up) / lead);
            auto          swap = [&](ExPolygon &island) {
                bool found = false;
                for (Polygon &hole : island.holes) {
                    Point  center;
                    double radius, nut;
                    if (is_pocket(hole, center, radius, nut) && pocket.continues(center, radius, nut, here)) {
                        hole  = nut > 0. ? ribbed_nut(hole, center, radius, spare, rise) : ribbed(center, here, spare, rise);
                        found = true;
                    }
                }
                return found;
            };
            bool found = false;
            for (LayerRegion *region : layer.regions())
                if (wants_ribs(region->region()))
                    for (Surface &surface : region->slices.surfaces)
                        found |= swap(surface.expolygon);
            if (found)
                for (ExPolygon &island : layer.lslices)
                    swap(island);
        }
    }
}

} // namespace Slic3r
