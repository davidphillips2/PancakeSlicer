#include "SolidTeeth.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "HoleWashers.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace Slic3r {

Polygons narrow_teeth(const Layer &layer)
{
    const ExPolygons &outline = layer.lslices;
    Polygons          teeth;
    for (const double width : { 3.2, 5.4, 8.4 }) {
        const float      half   = float(scale_(0.5 * width));
        const ExPolygons bodies = offset2_ex(outline, -half, half, jtRound);
        if (bodies.empty())
            continue;
        const Polygons reach = offset(bodies, 0.6f * half);
        for (const ExPolygon &piece : opening_ex(diff_ex(outline, offset_ex(bodies, float(scale_(0.05)))), float(scale_(0.3)))) {
            const double area = piece.area() * SCALING_FACTOR * SCALING_FACTOR;
            if (area > 150.)
                continue;
            const Polygons near = offset(piece, float(scale_(0.15)));
            size_t         ends = 0;
            double         body = 0.;
            for (const ExPolygon &island : bodies)
                if (get_extents(island).overlap(get_extents(near)))
                    if (const size_t touching = intersection_ex(ExPolygons{ island }, near).size(); touching > 0) {
                        ends += touching;
                        body = island.area() * SCALING_FACTOR * SCALING_FACTOR;
                    }
            if (ends == 1 && body > 2. * area && !diff_ex(ExPolygons{ piece }, reach).empty())
                append(teeth, to_polygons(piece));
        }
    }
    return teeth;
}

void reinforce_teeth(PrintObject &object)
{
    bool wanted = false;
    for (size_t region_id = 0; region_id < object.num_printing_regions(); ++region_id)
        wanted |= object.printing_region(region_id).config().reinforce_teeth.value;
    if (!wanted || object.print()->config().spiral_mode.value)
        return;
    const LayerPtrs      &layers = object.layers();
    std::vector<Polygons> teeth(layers.size());
    tbb::parallel_for(tbb::blocked_range<size_t>(0, layers.size()), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k)
            teeth[k] = narrow_teeth(*layers[k]);
    });
    for (size_t k = 1; k < layers.size(); ++k) {
        if (teeth[k].empty())
            continue;
        ExPolygons sparse_below;
        for (const LayerRegion *below : layers[k - 1]->regions())
            append(sparse_below, to_expolygons(below->fill_surfaces.filter_by_type(stInternal)));
        const ExPolygons solid_below = diff_ex(layers[k - 1]->lslices, sparse_below);
        for (LayerRegion *layerm : layers[k]->regions()) {
            if (!layerm->region().config().reinforce_teeth.value)
                continue;
            const float      line   = float(layerm->flow(frSolidInfill).scaled_spacing());
            const ExPolygons sparse = intersection_ex(to_expolygons(layerm->fill_surfaces.filter_by_type(stInternal)), offset_ex(solid_below, 0.5f * line));
            ExPolygons       solid  = opening_ex(intersection_ex(sparse, teeth[k]), 0.25f * line);
            append(solid, opening_ex(intersection_ex(sparse, offset(solid, float(scale_(1.5)))), 0.8f * line));
            solid = union_safety_offset_ex(solid);
            if (!solid.empty())
                print_solid(*layerm, solid);
        }
    }
}

} // namespace Slic3r
