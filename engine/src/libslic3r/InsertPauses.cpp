#include "InsertPauses.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "GCode/ToolOrdering.hpp"
#include "Geometry/ConvexHull.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <utility>

namespace Slic3r {

static Polygons plastic_near(const ExPolygons &outline, const Layer &layer)
{
    return ClipperUtils::clip_clipper_polygons_with_subject_bbox(layer.lslices, get_extents(outline).inflated(scale_(1.)));
}

static bool blocked(const ExPolygons &insert, const Layer &layer)
{
    return area(intersection_ex(insert, plastic_near(insert, layer))) > 0.15 * area(insert);
}

static bool slides_out(const ExPolygons &insert, const ConstLayerPtrsAdaptor &layers, size_t first, size_t last)
{
    BoundingBox around = get_extents(insert);
    for (size_t k = first; k <= last; ++k)
        around.merge(get_extents(layers[k]->lslices));
    const double away = 2. * around.size().cast<double>().norm();
    for (int turn = 0; turn < 24; ++turn) {
        const double angle = turn * PI / 12.;
        Points       swept = to_points(insert);
        const size_t count = swept.size();
        for (size_t i = 0; i < count; ++i)
            swept.emplace_back(swept[i] + Point(coord_t(away * std::cos(angle)), coord_t(away * std::sin(angle))));
        const ExPolygons path{ ExPolygon(Geometry::convex_hull(std::move(swept))) };
        bool             clear = true;
        for (size_t k = first; clear && k <= last; ++k)
            clear = intersection_ex(path, layers[k]->lslices).empty();
        if (clear)
            return true;
    }
    return false;
}

static bool find_pocket(const ExPolygons &outline, const ConstLayerPtrsAdaptor &layers, size_t top, InsertPocket &pocket)
{
    if (opening_ex(outline, float(scale_(1.2))).empty() || ! opening_ex(outline, float(scale_(20.))).empty())
        return false;
    const ExPolygons insert = offset_ex(outline, -float(scale_(0.4)));
    if (! blocked(insert, *layers[top + 1]))
        return false;
    const ExPolygons around = diff_ex(offset_ex(outline, float(scale_(0.6))), offset_ex(outline, float(scale_(0.3))));
    const double     height = layers[top]->print_z;
    size_t           bottom = top + 1;
    while (bottom > 0 && ! blocked(insert, *layers[bottom - 1])) {
        --bottom;
        const double open = area(diff_ex(around, plastic_near(around, *layers[bottom]))) / area(around);
        if (open > (height - layers[bottom]->bottom_z() < 0.6 + EPSILON ? 0.25 : 0.5))
            return false;
    }
    if (bottom == 0 || height - layers[bottom]->bottom_z() < 0.6 - EPSILON || slides_out(insert, layers, bottom, top))
        return false;
    pocket = { bottom, top + 1, outline };
    return true;
}

std::vector<InsertPocket> insert_pockets(const PrintObject &object)
{
    std::vector<InsertPocket>   pockets;
    const ConstLayerPtrsAdaptor layers = object.layers();
    std::list<LoadedLayer>      loaded;
    for (const Layer *layer : layers)
        loaded.emplace_back(*layer, Layer::Slices);
    for (size_t top = 1; top + 1 < layers.size(); ++top) {
        Polygons holes;
        for (const ExPolygon &island : layers[top]->lslices)
            append(holes, island.holes);
        for (Polygon &hole : holes)
            hole.make_counter_clockwise();
        const ExPolygons openings = diff_ex(holes, layers[top]->lslices);
        const ExPolygons covered  = opening_ex(intersection_ex(openings, layers[top + 1]->lslices), float(scale_(0.1)));
        for (const ExPolygon &outline : openings) {
            const BoundingBox box = get_extents(outline);
            if (std::none_of(covered.begin(), covered.end(), [&box](const ExPolygon &part) { return box.overlap(get_extents(part)); }))
                continue;
            if (InsertPocket pocket; find_pocket({ outline }, layers, top, pocket))
                pockets.emplace_back(std::move(pocket));
        }
    }
    return pockets;
}

void pause_for_inserts(ToolOrdering &ordering, const PrintObject &object)
{
    static const CustomGCode::Item pause{ 0., CustomGCode::PausePrint, 1, "", "" };
    for (const InsertPocket &pocket : insert_pockets(object))
        ordering.tools_for_layer(object.layers()[pocket.roof]->print_z).custom_gcode = &pause;
}

} // namespace Slic3r
