#include "SupportStrips.hpp"

#include "../ClipperUtils.hpp"
#include "../Layer.hpp"
#include "../Print.hpp"

#include <cmath>

namespace Slic3r {

static Polygons strips_across_lines(const ExPolygon &roof, const Polygons &held, double angle, double span, double strip, double edge)
{
    ExPolygon turned = roof;
    turned.rotate(-angle);
    const BoundingBox box   = get_extents(turned);
    const double      width = box.size().x();
    const int         spans = std::max(1, int(std::ceil(width / (span + 0.5 * strip))));
    Polygons          out;
    for (int i = 1; i < spans; ++i) {
        const double x = box.min.x() + width * i / spans;
        out.push_back(BoundingBox(Point(x - 0.5 * strip, double(box.min.y())), Point(x + 0.5 * strip, double(box.max.y()))).polygon());
    }

    Polylines rims = to_polylines(turned);
    Polygons  held_turned = held;
    polygons_rotate(held_turned, -angle);
    for (Polyline &rim : diff_pl(rims, held_turned)) {
        rim.simplify(scale_(0.1));
        bool   along_before = false;
        for (size_t i = 1; i < rim.points.size(); ++i) {
            const Point d     = rim.points[i] - rim.points[i - 1];
            const bool  along = std::abs(double(d.y())) < 0.03 * std::abs(double(d.x()));
            if (!along)
                polygons_append(out, offset(Polyline(rim.points[i - 1], rim.points[i]), float(edge)));
            else if (along_before)
                polygons_append(out, offset(Polyline(rim.points[i - 1], rim.points[i - 1] + Point(1, 0)), float(edge)));
            along_before = along;
        }
    }
    out = union_(out);
    polygons_rotate(out, angle);
    return out;
}

Polygons gaps_between_strips(const Layer &layer, double span_mm)
{
    Polygons open;
    if (layer.lower_layer == nullptr)
        return open;
    const double   span  = scale_(span_mm);
    const double   strip = scale_(std::max(2., layer.print_z / 25.));
    const Polygons held  = offset(layer.lower_layer->lslices, float(scale_(0.02)));
    for (const LayerRegion *region : layer.regions()) {
        const double walls = region->region().config().wall_loops.value * region->flow(frPerimeter).scaled_spacing() + scale_(0.1);
        const double edge  = std::max(strip, walls + scale_(0.8));
        for (const Surface &surface : region->fill_surfaces.surfaces) {
            if (surface.surface_type != stBottomBridge || surface.bridge_angle < 0.)
                continue;
            const ExPolygons reach = intersection_ex(offset_ex(surface.expolygon, float(walls)), layer.lslices);
            for (const ExPolygon &roof : diff_ex(reach, layer.lower_layer->lslices)) {
                if (opening_ex(ExPolygons{ roof }, float(scale_(1.5))).empty())
                    continue;
                const Polygons beside = ClipperUtils::clip_clipper_polygons_with_subject_bbox(held, get_extents(roof).inflated(coord_t(edge)));
                ExPolygons     gaps   = opening_ex(diff_ex(ExPolygons{ roof }, strips_across_lines(roof, beside, surface.bridge_angle, span, strip, edge)), float(scale_(1.5)));
                Polygons   small;
                for (const ExPolygon &piece : diff_ex(ExPolygons{ roof }, gaps))
                    if (piece.area() < 4. * strip * strip)
                        polygons_append(small, offset(piece, float(0.5 * strip)));
                gaps = opening_ex(diff_ex(gaps, small), float(scale_(1.5)));
                if (area(gaps) > 0.25 * roof.area())
                    polygons_append(open, to_polygons(gaps));
            }
        }
    }
    return open;
}

bool is_support_strip(const ExPolygon &shape)
{
    return area(opening_ex(ExPolygons{ shape }, float(scale_(2.5)))) < 0.5 * shape.area();
}

}
