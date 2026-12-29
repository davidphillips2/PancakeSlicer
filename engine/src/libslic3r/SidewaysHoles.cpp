#include "SidewaysHoles.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "Geometry.hpp"
#include "Geometry/Circle.hpp"
#include "Layer.hpp"
#include "Model.hpp"
#include "Point.hpp"
#include "Polygon.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "TriangleMesh.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tbb/parallel_for.h>
#include <utility>
#include <vector>

namespace Slic3r {

namespace {

struct SidewaysHole
{
    Vec2d  from, to, across;
    double z, radius;
    bool   thin = false;
};

struct RoofShape
{
    RoofShape(const Layer &layer, const SidewaysHole &hole)
    {
        const double h     = layer.height;
        const double up    = layer.slice_z - hole.z;
        const double reach = hole.radius + 0.5 * h;
        width              = layer.regions().front()->flow(frExternalPerimeter).width();
        plain              = std::abs(up) < reach ? std::sqrt(reach * reach - up * up) - 0.5 * h : 0.;
        half               = plain;
        const double slope = std::min(0.5 * width / h, 1.75);
        const double steep = std::sqrt(1. + slope * slope);
        const double sag   = std::max(0., std::sqrt(4. * h * width / PI) - h);
        if (!hole.thin && up * steep > reach * slope && up - 0.5 * h < hole.radius + sag)
            half = std::max(plain, reach * steep - slope * up - 0.5 * h);
    }

    double width, plain, half;
};

void find_sideways_holes(const ModelVolume &volume, const Transform3d &trafo, std::vector<SidewaysHole> &found)
{
    indexed_triangle_set its = volume.mesh().its;
    its_transform(its, trafo * volume.get_matrix(), true);
    const std::vector<Vec3f>    normals    = its_face_normals(its);
    const std::vector<Vec3i32>  neighbors  = its_face_neighbors_par(its);
    const double                hollow     = volume.is_negative_volume() ? -1. : 1.;
    std::vector<char>           used(its.indices.size(), 0);
    auto bends_around = [&](int a, int b, const Vec3d &axis) {
        const Vec3d na = normals[a].cast<double>(), nb = normals[b].cast<double>();
        if (used[b] || std::abs(nb.dot(axis)) > 0.02 || na.dot(nb) < std::cos(Geometry::deg2rad(40.)))
            return false;
        const Vec3d corner = its.vertices[its.indices[a][0]].cast<double>();
        for (int k = 0; k < 3; ++k)
            if (hollow * na.dot(its.vertices[its.indices[b][k]].cast<double>() - corner) < -0.001)
                return false;
        return true;
    };
    for (size_t seed = 0; seed < its.indices.size(); ++seed) {
        for (int side = 0; side < 3 && !used[seed]; ++side) {
            const int next = neighbors[seed][side];
            if (next < 0 || normals[seed].dot(normals[next]) > 0.99999f)
                continue;
            const Vec3d edge = (its.vertices[its.indices[seed][(side + 1) % 3]] - its.vertices[its.indices[seed][side]]).cast<double>();
            if (edge.norm() < 0.3 || std::abs(edge.z()) > 0.002 * edge.norm() || !bends_around(int(seed), next, edge.normalized()))
                continue;
            const Vec3d      axis = edge.normalized();
            std::vector<int> wall{ int(seed) };
            used[seed] = 1;
            for (size_t i = 0; i < wall.size(); ++i)
                for (int k = 0; k < 3; ++k)
                    if (const int n = neighbors[wall[i]][k]; n >= 0 && bends_around(wall[i], n, axis)) {
                        used[n] = 1;
                        wall.emplace_back(n);
                    }
            const Vec2d along  = axis.head<2>().normalized();
            const Vec2d across = Vec2d(-along.y(), along.x());
            Vec2ds      profile;
            double      lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
            for (int f : wall)
                for (int k = 0; k < 3; ++k) {
                    const Vec3d p = its.vertices[its.indices[f][k]].cast<double>();
                    profile.emplace_back(p.head<2>().dot(across), p.z());
                    lo = std::min(lo, p.head<2>().dot(along));
                    hi = std::max(hi, p.head<2>().dot(along));
                }
            const Geometry::Circled circle = Geometry::circle_taubin_newton(profile);
            std::vector<double> angles;
            bool                round = circle.radius > 0.5 && circle.radius < 12.6;
            for (const Vec2d &p : profile) {
                const Vec2d d = p - circle.center;
                round &= std::abs(d.norm() - circle.radius) < 0.02;
                angles.emplace_back(std::atan2(d.y(), d.x()));
            }
            std::sort(angles.begin(), angles.end());
            for (size_t i = 0; i < angles.size(); ++i)
                round &= (i + 1 < angles.size() ? angles[i + 1] : angles.front() + 2. * PI) - angles[i] < 0.5 * PI;
            if (round)
                found.push_back({ along * lo + across * circle.center.x(), along * hi + across * circle.center.x(), across, circle.center.y(), circle.radius });
            else if (wall.size() < 8)
                for (int f : wall)
                    used[f] = f == int(seed);
        }
    }
}

} // namespace

void fit_sideways_holes(PrintObject &object)
{
    const LayerPtrs &layers = object.layers();
    auto             enabled = [](const LayerRegion *region) { return region->region().config().fit_sideways_holes.value; };
    if (layers.empty() || std::none_of(layers.front()->regions().begin(), layers.front()->regions().end(), enabled))
        return;
    std::vector<SidewaysHole> holes;
    for (const ModelVolume *volume : object.model_object()->volumes)
        if (volume->is_model_part() || volume->is_negative_volume())
            find_sideways_holes(*volume, object.trafo_centered(), holes);
    if (holes.empty())
        return;
    const auto strip = [](const SidewaysHole &hole, double from, double to) {
        const Vec2d near = from * hole.across, far = to * hole.across;
        Polygon     out{ Point::new_scale(hole.from + near), Point::new_scale(hole.from + far), Point::new_scale(hole.to + far), Point::new_scale(hole.to + near) };
        out.make_counter_clockwise();
        return out;
    };
    tbb::parallel_for(size_t(0), holes.size(), [&](size_t k) {
        SidewaysHole &hole = holes[k];
        for (const Layer *layer : layers) {
            const RoofShape roof(*layer, hole);
            if (roof.half <= roof.plain + EPSILON)
                continue;
            const Polygons wall{ strip(hole, roof.half, roof.half + roof.width), strip(hole, -roof.half - roof.width, -roof.half) };
            ExPolygons     left;
            for (const LayerRegion *region : layer->regions())
                append(left, intersection_ex(to_expolygons(region->slices.surfaces), wall));
            if (area(union_ex(left)) < 0.9 * area(wall)) {
                hole.thin = true;
                return;
            }
        }
    });
    std::vector<Polygons> cuts(layers.size());
    tbb::parallel_for(size_t(0), layers.size(), [&](size_t i) {
        const Layer &layer = *layers[i];
        const double h     = layer.height;
        for (const SidewaysHole &hole : holes) {
            const double up   = layer.slice_z - hole.z;
            const double half = RoofShape(layer, hole).half;
            if (half < 0.1)
                continue;
            const Polygon cut = strip(hole, -half, half);
            if (up - 0.5 * h > hole.radius) {
                ExPolygons above;
                if (i + 3 < layers.size())
                    for (const LayerRegion *region : layers[i + 3]->regions())
                        append(above, to_expolygons(region->slices.surfaces));
                ExPolygons roof;
                for (const LayerRegion *region : layer.regions())
                    append(roof, intersection_ex(to_expolygons(region->slices.surfaces), Polygons{ cut }));
                if (!opening_ex(diff_ex(roof, above), float(scale_(0.05))).empty())
                    continue;
            }
            const double open = std::abs(up) < hole.radius ? std::sqrt(hole.radius * hole.radius - up * up) - 0.05 : 0.;
            if (open <= 0.)
                cuts[i].emplace_back(cut);
            else if (open < half) {
                cuts[i].emplace_back(strip(hole, open, half));
                cuts[i].emplace_back(strip(hole, -half, -open));
            }
        }
    });
    tbb::parallel_for(size_t(0), layers.size(), [&](size_t i) {
        if (!cuts[i].empty())
            for (LayerRegion *region : layers[i]->regions())
                if (enabled(region))
                    region->slices.set(diff_ex(to_expolygons(region->slices.surfaces), cuts[i]), stInternal);
    });
}

} // namespace Slic3r
