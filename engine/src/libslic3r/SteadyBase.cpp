#include "SteadyBase.hpp"

#include "ClipperUtils.hpp"
#include "ConnectedBodies.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "Geometry/ConvexHull.hpp"
#include "HoleWashers.hpp"
#include "Layer.hpp"
#include "Point.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace Slic3r {

namespace {

constexpr double FirmAngle = 35. * PI / 180.;
constexpr double LeastLean = 20. * PI / 180.;

struct Cell { Vec3d at; double gain; };

struct Edge { Vec2d inward; double offset; };

struct Weight
{
    Vec3d  moment { Vec3d::Zero() };
    double mass { 0. };

    void add(const Vec3d &at, double m) { moment += at * m; mass += m; }
    void add(const ExPolygon &shape, double z, double thickness)
    {
        for (size_t i = 0; i <= shape.holes.size(); ++i) {
            const Polygon &ring = i == 0 ? shape.contour : shape.holes[i - 1];
            const double   area = ring.area() * SCALING_FACTOR * SCALING_FACTOR;
            if (std::abs(area) < 1e-6)
                continue;
            const Vec2d center = unscale(ring.centroid());
            add(Vec3d(center.x(), center.y(), z), area * thickness);
        }
    }
};

struct Body
{
    Weight            weight;
    Points            feet;
    std::vector<Edge> edges;
    std::vector<Cell> cells;
};

struct Plane { Vec3d up { Vec3d::UnitZ() }; double level { -1e9 }; double angle { 0. }; };

double tipping_angle(const std::vector<Edge> &edges, const Weight &weight)
{
    const Vec3d center = weight.moment / weight.mass;
    double      reach  = 1e9;
    for (const Edge &edge : edges)
        reach = std::min(reach, edge.inward.dot(center.head<2>()) - edge.offset);
    return std::atan2(reach, center.z());
}

Plane best_level(const Body &body, const Vec3d &up)
{
    std::vector<std::pair<double, size_t>> order;
    order.reserve(body.cells.size());
    for (size_t i = 0; i < body.cells.size(); ++i)
        order.emplace_back(up.dot(body.cells[i].at), i);
    std::sort(order.begin(), order.end());
    const double start  = tipping_angle(body.edges, body.weight);
    const double most   = body.weight.mass * (start > 0. ? 1.3 : 1.5);
    Weight       weight = body.weight;
    std::vector<Plane> steps;
    for (size_t i = 0; i < order.size() && weight.mass <= most; ++i) {
        weight.add(body.cells[order[i].second].at, body.cells[order[i].second].gain);
        if (i % (1 + order.size() / 100) == 0)
            steps.push_back({ up, order[i].first + 1e-6, tipping_angle(body.edges, weight) });
    }
    Plane best;
    best.angle = start;
    for (const Plane &step : steps)
        if (step.angle > best.angle)
            best = step;
    const double enough = std::min(FirmAngle, start + 0.95 * (best.angle - start));
    for (const Plane &step : steps)
        if (step.angle >= enough)
            return step;
    return best;
}

Plane best_plane(const Body &body)
{
    Plane  best;
    double lean = LeastLean, turn = 0.;
    best.angle = tipping_angle(body.edges, body.weight);
    auto   attempt = [&](double l, double t) {
        l = std::clamp(l, LeastLean, 0.5 * PI);
        const Plane plane = best_level(body, Vec3d(std::sin(l) * std::cos(t), std::sin(l) * std::sin(t), std::cos(l)));
        if (plane.angle > best.angle + 1e-4) {
            best = plane;
            lean = l;
            turn = t;
        }
    };
    for (double l = LeastLean; l < 0.51 * PI; l += PI / 18.)
        for (int t = 0; t < 16; ++t)
            attempt(l, t * PI / 8.);
    for (double step = PI / 24.; step > 0.02; step *= 0.5) {
        const double l = lean, t = turn;
        for (int i = -1; i <= 1; ++i)
            for (int j = -1; j <= 1; ++j)
                attempt(l + i * step, t + 1.5 * j * step);
    }
    return best;
}

} // namespace

bool weigh_down_base(PrintObject &object)
{
    if (!object.config().weigh_down_base.value || object.layers().empty() || object.print()->config().spiral_mode.value)
        return true;
    const LayerPtrs &layers = object.layers();

    std::vector<const ExPolygons *> islands;
    for (const Layer *layer : layers)
        islands.emplace_back(&layer->lslices);
    size_t                                 count = 0;
    const std::vector<std::vector<size_t>> owner = connected_bodies(islands, count);
    std::vector<Body>                      bodies(count);
    auto body_of = [&](size_t k, const ExPolygon &part) {
        for (size_t a = 0; count > 1 && a < layers[k]->lslices.size(); ++a)
            if (layers[k]->lslices_bboxes[a].contains(part.contour.front()) && layers[k]->lslices[a].contour.contains(part.contour.front()))
                return owner[k][a];
        return size_t(0);
    };

    BoundingBox size;
    for (const Layer *layer : layers)
        for (const BoundingBox &box : layer->lslices_bboxes)
            size.merge(box);
    const double floor = layers.front()->bottom_z(), tall = layers.back()->print_z - floor;
    const double pitch = std::max({ 1., unscale<double>(size.size().x()) / 40., unscale<double>(size.size().y()) / 40., tall / 40. });
    const coord_t step = scale_(pitch);

    for (size_t k = 0; k < layers.size(); ++k) {
        const Layer &layer = *layers[k];
        const double z = 0.5 * (layer.bottom_z() + layer.print_z) - floor;
        for (size_t a = 0; a < layer.lslices.size(); ++a) {
            Body &body = bodies[owner[k][a]];
            body.weight.add(layer.lslices[a], z, layer.height);
            if (k == 0)
                append(body.feet, layer.lslices[a].contour.points);
        }
        const bool sample = k > 0 && std::floor((layer.print_z - floor) / pitch) > std::floor((layer.bottom_z() - floor) / pitch);
        for (const LayerRegion *region : layer.regions()) {
            const double air = 1. - region->region().config().sparse_infill_density.value / 100.;
            if (air < 0.01)
                continue;
            for (const Surface &surface : region->fill_surfaces.surfaces) {
                if (surface.surface_type != stInternal)
                    continue;
                Body &body = bodies[body_of(k, surface.expolygon)];
                body.weight.add(surface.expolygon, z, -air * layer.height);
                if (!sample)
                    continue;
                const BoundingBox box = get_extents(surface.expolygon);
                const Point       from = size.min + Point(step / 2, step / 2) + (box.min - size.min) / step * step;
                for (coord_t x = from.x(); x < box.max.x(); x += step)
                    for (coord_t y = from.y(); y < box.max.y(); y += step)
                        if (const Point at(x, y); surface.expolygon.contains(at))
                            body.cells.push_back({ Vec3d(unscale<double>(x), unscale<double>(y), z), air * pitch * pitch * pitch });
            }
        }
    }

    bool               stands = true;
    std::vector<Plane> planes(count);
    for (size_t b = 0; b < count; ++b) {
        Body &body = bodies[b];
        if (body.feet.size() < 3 || body.cells.empty() || body.weight.mass <= 0.)
            continue;
        const Polygon hull = Geometry::convex_hull(body.feet);
        for (const Line &line : hull.lines()) {
            const Vec2d a = unscale(line.a), along = (unscale(line.b) - a).normalized(), inward(-along.y(), along.x());
            body.edges.push_back({ inward, inward.dot(a) });
        }
        if (body.edges.empty() || tipping_angle(body.edges, body.weight) >= FirmAngle)
            continue;
        if (const Plane plane = best_plane(body); plane.angle > 0.)
            planes[b] = plane;
        else
            stands = false;
    }

    const double far = 2. * (unscale<double>(size.size().x()) + unscale<double>(size.size().y())) + 10.;
    for (size_t k = 0; k < layers.size(); ++k) {
        const double z = 0.5 * (layers[k]->bottom_z() + layers[k]->print_z) - floor;
        for (LayerRegion *region : layers[k]->regions()) {
            ExPolygons solid;
            for (const Surface &surface : region->fill_surfaces.surfaces) {
                if (surface.surface_type != stInternal)
                    continue;
                const Plane &plane = planes[body_of(k, surface.expolygon)];
                const Vec2d  slope = plane.up.head<2>();
                const double left  = plane.level - plane.up.z() * z;
                if (slope.norm() < 1e-3) {
                    if (left > 0.)
                        solid.push_back(surface.expolygon);
                    continue;
                }
                const Vec2d out = slope.normalized(), side(-out.y(), out.x()), middle = unscale(size.center());
                const Vec2d edge = middle + out * (left / slope.norm() - out.dot(middle));
                Polygon     half;
                for (const Vec2d &corner : { Vec2d(edge - side * far), Vec2d(edge + side * far), Vec2d(edge + side * far - out * 2. * far), Vec2d(edge - side * far - out * 2. * far) })
                    half.points.push_back(Point::new_scale(corner.x(), corner.y()));
                half.make_counter_clockwise();
                append(solid, intersection_ex(ExPolygons{ surface.expolygon }, Polygons{ half }));
            }
            if (!solid.empty())
                print_solid(*region, opening_ex(solid, 0.5f * float(region->flow(frSolidInfill).scaled_spacing())));
        }
    }
    return stands;
}

} // namespace Slic3r
