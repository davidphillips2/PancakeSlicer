#include "HoveringFeet.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <vector>

namespace Slic3r {

void extend_hovering_feet(PrintObject &object)
{
    if (!object.config().extend_hovering_feet.value || object.config().raft_layers.value > 0 || object.print()->config().spiral_mode.value ||
        object.print()->config().belt_printer.value)
        return;
    const LayerPtrs &layers = object.layers();
    if (layers.empty())
        return;
    const float line = float(layers.front()->regions().front()->flow(frExternalPerimeter).scaled_width());
    auto        printed = [line](const ExPolygons &slices) { return opening_ex(slices, 0.4f * line); };
    const double smallest = scale_(1.) * scale_(2.);
    ExPolygons   below    = printed(layers.front()->lslices);
    ExPolygons   taken    = below;
    for (size_t k = 1; k + 1 < layers.size() && layers[k]->print_z - layers[k]->height < 1. + EPSILON; ++k) {
        ExPolygons       islands = printed(layers[k]->lslices);
        const ExPolygons next    = printed(layers[k + 1]->lslices);
        ExPolygons       feet;
        for (const ExPolygon &island : islands)
            if (intersection_ex(ExPolygons{ island }, below).empty())
                for (const ExPolygon &above : next)
                    if (!intersection_ex(ExPolygons{ island }, ExPolygons{ above }).empty())
                        append(feet, intersection_ex(ExPolygons{ above }, offset_ex(island, 2.f * line)));
        feet = diff_ex(union_ex(feet), offset_ex(taken, line));
        feet.erase(std::remove_if(feet.begin(), feet.end(), [smallest](const ExPolygon &foot) { return foot.area() < smallest; }), feet.end());
        if (!feet.empty()) {
            for (size_t j = 0; j <= k; ++j) {
                for (size_t r = 0; r < layers[j]->regions().size(); ++r) {
                    LayerRegion *region = layers[j]->regions()[r];
                    region->slices.set(union_ex(to_expolygons(region->slices.surfaces),
                                                intersection_ex(feet, to_expolygons(layers[k + 1]->regions()[r]->slices.surfaces))), stInternal);
                }
                layers[j]->lslices = union_ex(layers[j]->lslices, feet);
            }
            islands = printed(layers[k]->lslices);
        }
        taken = union_ex(taken, islands);
        below = std::move(islands);
    }
}

} // namespace Slic3r
