#include "SolidFeet.hpp"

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
#include <cmath>
#include <utility>
#include <vector>

namespace Slic3r {

static ExPolygons thicker_than(ExPolygons outline, double thickness)
{
    for (ExPolygon &island : outline)
        island.holes.erase(std::remove_if(island.holes.begin(), island.holes.end(),
                                          [&](const Polygon &hole) { return std::abs(hole.area()) < scale_(scale_(150.)); }),
                           island.holes.end());
    const float half = float(scale_(0.5 * thickness));
    return offset_ex(offset_ex(outline, -half, jtMiter), half + float(scale_(0.1)), jtMiter);
}

void reinforce_feet(PrintObject &object)
{
    bool wanted = false;
    for (size_t region_id = 0; region_id < object.num_printing_regions(); ++region_id)
        wanted |= object.printing_region(region_id).config().reinforce_feet.value;
    if (!wanted)
        return;
    const LayerPtrs &layers = object.layers();
    const int        count  = int(layers.size());
    const auto       walk   = [&](int from, int way, double distance) {
        int k = from;
        while (k >= 0 && k < count && std::abs(layers[k]->print_z - layers[from]->print_z) < distance - EPSILON)
            k += way;
        return k;
    };
    const auto foot_of = [&](int slim, int away) {
        ExPolygons       foot;
        const ExPolygons step = opening_ex(diff_ex(layers[slim - away]->lslices, layers[slim]->lslices), float(scale_(1.)));
        if (!step.empty())
            for (const double thickness : { 4., 6., 8., 10., 12., 14., 16. })
                if (const int top = walk(slim, away, thickness); top >= 0 && top < count) {
                    const ExPolygons rising = intersection_ex(intersection_ex(layers[slim]->lslices, layers[top]->lslices),
                                                              offset_ex(step, float(scale_(thickness))));
                    if (!rising.empty())
                        append(foot, diff_ex(rising, thicker_than(layers[slim]->lslices, thickness)));
                }
        return foot;
    };
    std::vector<ExPolygons> feet_up(count), feet_down(count), feet(count);
    tbb::parallel_for(tbb::blocked_range<int>(1, std::max(1, count)), [&](const tbb::blocked_range<int> &range) {
        for (int k = range.begin(); k < range.end(); ++k) {
            feet_up[k]       = foot_of(k, 1);
            feet_down[k - 1] = foot_of(k - 1, -1);
        }
    });
    const auto add_foot = [&](const ExPolygons &foot, int slim, int away) {
        if (foot.empty())
            return;
        for (int k = slim, end = walk(slim, away, 2.); k != end; k += away)
            append(feet[k], foot);
        for (int k = slim - away, end = walk(slim - away, -away, 1.); k != end; k -= away)
            append(feet[k], foot);
    };
    for (int k = 0; k < count; ++k) {
        add_foot(feet_up[k], k, 1);
        add_foot(feet_down[k], k, -1);
    }
    tbb::parallel_for(tbb::blocked_range<int>(0, count), [&](const tbb::blocked_range<int> &range) {
        for (int k = range.begin(); k < range.end(); ++k) {
            if (feet[k].empty())
                continue;
            for (LayerRegion *layerm : layers[k]->regions()) {
                if (!layerm->region().config().reinforce_feet.value)
                    continue;
                const ExPolygons sparse = to_expolygons(layerm->fill_surfaces.filter_by_type(stInternal));
                const float      line   = float(layerm->flow(frSolidInfill).scaled_spacing());
                ExPolygons       solid  = opening_ex(intersection_ex(sparse, union_ex(feet[k])), line);
                if (solid.empty())
                    continue;
                const double too_small = scale_(scale_(layerm->region().config().minimum_sparse_infill_area.value));
                for (ExPolygon &rest : diff_ex(sparse, solid))
                    if (rest.area() < too_small)
                        solid.emplace_back(std::move(rest));
                print_solid(*layerm, union_safety_offset_ex(solid), true);
            }
        }
    });
}

} // namespace Slic3r
