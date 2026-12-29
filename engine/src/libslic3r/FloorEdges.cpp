#include "FloorEdges.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "VaseSlopes.hpp"
#include "libslic3r.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <vector>

namespace Slic3r {

static void seal_group(const LayerRegionPtrs &group, bool vase, size_t k, const std::vector<ExPolygons> &tops, const std::vector<ExPolygons> &bottoms)
{
    const auto sealed = std::find_if(group.begin(), group.end(), [](const LayerRegion *layerm) { return layerm->region().config().seal_floor_edges.value; });
    if (sealed == group.end() || (!vase && std::any_of(group.begin(), group.end(), [](const LayerRegion *layerm) {
            return layerm->region().config().alternate_extra_wall.value && layerm->region().config().sparse_infill_density.value > 0.;
        })))
        return;
    const PrintRegionConfig &config = (*sealed)->region().config();
    const int                loops  = config.wall_loops.value;
    if (loops < 1)
        return;
    const float walls = float(loops) * float((*sealed)->flow(frPerimeter).scaled_spacing());
    ExPolygons  islands;
    for (const LayerRegion *layerm : group)
        append(islands, to_expolygons(layerm->slices.surfaces));
    if (group.size() > 1)
        islands = union_safety_offset_ex(islands);
    for (size_t i = 0; i < islands.size(); ++i) {
        const ExPolygon &island   = islands[i];
        const ExPolygons interior = offset_ex(island, -walls);
        const double     inside   = 0.5 * area(interior);
        if (inside <= 0.)
            continue;
        int below = -1;
        if (vase) {
            if (int(k) < config.bottom_shell_layers.value)
                below = config.bottom_shell_layers.value - 1 - int(k);
        } else {
            const int top = config.top_shell_layers.value, bottom = config.bottom_shell_layers.value;
            int       above = -1, under = -1;
            for (int j = 0; j < bottom && j <= int(k) && under < 0; ++j)
                if (area(intersection_ex({ island }, bottoms[k - j])) > inside)
                    under = j;
            const int reach = under < 0 ? top : top + bottom - under;
            for (int j = 0; j < reach && k + j < tops.size() && above < 0; ++j)
                if (area(intersection_ex({ island }, tops[k + j])) > inside)
                    above = j;
            below = above >= 0 ? above : under;
        }
        if (below < 0)
            continue;
        const int adjustment = vase || loops == 1 ? below % 2 : below % 2 - 1;
        if (adjustment < 0) {
            const Layer *lower = (*sealed)->layer()->lower_layer;
            if (lower && !diff_ex(island, lower->lslices, ApplySafetyOffset::Yes).empty())
                continue;
            if (!diff_ex(island, offset_ex(interior, walls), ApplySafetyOffset::Yes).empty())
                continue;
        }
        const unsigned short extra = static_cast<unsigned short>(adjustment);
        if (group.size() == 1) {
            group.front()->slices.surfaces[i].extra_perimeters = extra;
            continue;
        }
        const BoundingBox box = get_extents(island);
        for (LayerRegion *layerm : group)
            for (Surface &surface : layerm->slices.surfaces)
                if (box.overlap(get_extents(surface.expolygon)) && area(intersection_ex({ surface.expolygon }, { island })) > 0.5 * surface.expolygon.area())
                    surface.extra_perimeters = extra;
    }
}

void seal_floor_edges(PrintObject &object)
{
    bool enabled = false;
    for (size_t region_id = 0; region_id < object.num_printing_regions(); ++region_id)
        enabled |= object.printing_region(region_id).config().seal_floor_edges.value;
    if (!enabled)
        return;
    const auto   layers = object.layers();
    const size_t count  = layers.size();
    const bool   vase   = object.print()->config().spiral_mode.value;
    std::vector<ExPolygons> tops(count), bottoms(count);
    tbb::parallel_for(tbb::blocked_range<size_t>(0, count), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k) {
            const float line = float(layers[k]->regions().front()->flow(frPerimeter).scaled_width());
            if (k + 1 < count)
                tops[k] = opening_ex(diff_ex(layers[k]->lslices, layers[k + 1]->lslices), 2.f * line);
            bottoms[k] = k == 0 ? layers[k]->lslices : opening_ex(diff_ex(layers[k]->lslices, layers[k - 1]->lslices), 2.f * line);
        }
    });
    tbb::parallel_for(tbb::blocked_range<size_t>(0, count), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k) {
            if (!vase && meets_curved_top(*layers[k]))
                continue;
            const LayerRegionPtrs &regions = layers[k]->regions();
            std::vector<char>      done(regions.size(), 0);
            for (size_t first = 0; first < regions.size(); ++first) {
                if (done[first] || regions[first]->slices.empty())
                    continue;
                LayerRegionPtrs group{ regions[first] };
                for (size_t other = first + 1; other < regions.size(); ++other)
                    if (!done[other] && !regions[other]->slices.empty() && regions[other]->region().gradient_volume_id() == regions[first]->region().gradient_volume_id() &&
                        Layer::is_perimeter_compatible(*object.print(), regions[first]->region(), regions[other]->region())) {
                        group.emplace_back(regions[other]);
                        done[other] = 1;
                    }
                seal_group(group, vase, k, tops, bottoms);
            }
        }
    });
}

} // namespace Slic3r
