#include "HangingHoles.hpp"

#include "BoundingBox.hpp"
#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "Geometry.hpp"
#include "Layer.hpp"
#include "Polyline.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>
#include <vector>

namespace Slic3r {

static Polygon box_around(Polygon hole, double angle, coord_t reach = 0)
{
    hole.rotate(-angle);
    BoundingBox box = get_extents(hole);
    box.min.x() -= reach;
    box.max.x() += reach;
    Polygon out = box.polygon();
    out.rotate(angle);
    return out;
}

static bool steps(const LayerRegion &layerm)
{
    return layerm.region().config().counterbore_hole_bridging.value == chbStepped && !layerm.slices.empty();
}

static double best_direction(const ExPolygon &gap, const Polygons &holes, const Polygons &walls, coord_t reach, double &loose)
{
    std::vector<double> angles{ 0., 0.5 * PI };
    auto add_long_edges = [&angles](const Polygon &outline) {
        for (const Line &edge : outline.lines())
            if (edge.length() > 0.1 * outline.length()) {
                angles.emplace_back(edge.direction());
                angles.emplace_back(edge.direction() + 0.5 * PI);
            }
    };
    add_long_edges(gap.contour);
    for (const Polygon &hole : holes)
        add_long_edges(hole);

    using Score = std::tuple<double, double, double>;
    double best = 0.;
    Score  best_score{ std::numeric_limits<double>::max(), 0., 0. };
    for (double angle : angles) {
        Polygons slots;
        double   box_area = 0.;
        for (const Polygon &hole : holes) {
            slots.emplace_back(box_around(hole, angle, reach));
            box_area += box_around(hole, angle).area();
        }
        const Vec2d along(std::cos(angle), std::sin(angle));
        double      unheld = 0., span = 0.;
        for (const Line &edge : to_lines(diff_pl(to_polylines(diff_ex(gap, slots)), walls))) {
            const Vec2d v = (edge.b - edge.a).cast<double>();
            if (std::abs(cross2(along, v)) > 0.1 * v.norm())
                unheld += v.norm();
            span = std::max(span, v.norm());
        }
        const Score score{ std::round(unscaled(unheld)), std::round(10. * unscaled(unscaled(box_area))), std::round(10. * unscaled(span)) };
        if (score < best_score) {
            best       = angle;
            best_score = score;
            loose      = unheld;
        }
    }
    return best;
}

void step_hanging_holes(PrintObject &object)
{
    const LayerPtrs                     &layers = object.layers();
    std::vector<std::array<Polygons, 3>> found(layers.size());
    for (size_t k = 1; k + 3 < layers.size(); ++k) {
        const LayerRegionPtrs &regions = layers[k]->regions();
        if (std::none_of(regions.begin(), regions.end(), [](const LayerRegion *layerm) { return steps(*layerm); }))
            continue;
        const ExPolygons &below = layers[k - 1]->lslices;
        const float       line  = float(regions.front()->flow(frPerimeter).scaled_width());
        for (const ExPolygon &gap : opening_ex(diff_ex(layers[k]->lslices, below), line)) {
            Polygons holes;
            for (const ExPolygon &island : layers[k]->lslices)
                for (Polygon hole : island.holes) {
                    hole.make_counter_clockwise();
                    if (gap.contour.contains(hole.points.front()) && intersection_ex(offset(hole, line), below).empty())
                        holes.emplace_back(std::move(hole));
                }
            if (holes.empty())
                continue;
            const Polygons around = offset(gap.contour, line);
            const Polygons walls  = offset(intersection_ex(around, below), 0.1f * line);
            double         loose = 0.;
            const coord_t  reach  = coord_t(gap.contour.length());
            const double   angle  = best_direction(gap, holes, walls, reach, loose);
            if (loose > line)
                continue;
            std::array<Polygons, 3> cut;
            for (const Polygon &hole : holes) {
                const Polygon box = box_around(hole, angle);
                cut[0].emplace_back(box_around(hole, angle, reach));
                cut[1].emplace_back(box);
                append(cut[2], intersection(box, box_around(hole, angle + 0.25 * PI)));
            }
            const Polygons cores = offset(holes, -0.5f * line);
            const Polygons rim   = intersection(offset(cut[1], 2.f * line), around);
            const bool     clear = std::all_of(layers.begin() + k + 1, layers.begin() + k + 4, [&](const Layer *above) {
                Polygons solid = to_polygons(above->lslices);
                append(solid, holes);
                return intersection_ex(cores, above->lslices).empty() && opening_ex(diff_ex(rim, solid), 0.25f * line).empty();
            });
            if (!clear)
                continue;
            for (size_t i = 0; i < cut.size(); ++i)
                append(found[k][i], diff(intersection(cut[i], around), below));
        }
    }
    for (size_t k = 1; k < layers.size(); ++k) {
        Polygons cut;
        for (size_t i = 0; i < std::min<size_t>(3, k); ++i)
            append(cut, found[k - i][i]);
        if (cut.empty())
            continue;
        for (LayerRegion *layerm : layers[k]->regions()) {
            if (!steps(*layerm))
                continue;
            Surfaces rest;
            for (const Surface &surface : layerm->slices.surfaces)
                for (ExPolygon &part : diff_ex(ExPolygons{ surface.expolygon }, cut))
                    rest.emplace_back(surface, std::move(part));
            layerm->slices.set(std::move(rest));
        }
        layers[k]->make_slices();
    }
}

} // namespace Slic3r
