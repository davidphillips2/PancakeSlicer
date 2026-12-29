#include "HiddenColours.hpp"

#include "ClipperUtils.hpp"
#include "Color.hpp"
#include "ExPolygon.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <map>
#include <utility>
#include <vector>

namespace Slic3r {

static int only_filament(const PrintRegionConfig &config)
{
    const int filament = config.outer_wall_filament_id.value;
    for (int other : { config.inner_wall_filament_id.value, config.sparse_infill_filament_id.value, config.internal_solid_filament_id.value,
                       config.top_surface_filament_id.value, config.bottom_surface_filament_id.value })
        if (other != filament)
            return 0;
    return filament;
}

static bool differs_only_in_filament(PrintRegionConfig a, const PrintRegionConfig &b)
{
    a.outer_wall_filament_id.value     = b.outer_wall_filament_id.value;
    a.inner_wall_filament_id.value     = b.inner_wall_filament_id.value;
    a.sparse_infill_filament_id.value  = b.sparse_infill_filament_id.value;
    a.internal_solid_filament_id.value = b.internal_solid_filament_id.value;
    a.top_surface_filament_id.value    = b.top_surface_filament_id.value;
    a.bottom_surface_filament_id.value = b.bottom_surface_filament_id.value;
    return a == b;
}

void merge_hidden_colours(PrintObject &object)
{
    const PrintConfig  &config  = object.print()->config();
    const size_t        regions = object.num_printing_regions();
    const LayerPtrs    &layers  = object.layers();
    if (!object.config().skip_hidden_colors || regions < 2)
        return;
    for (size_t r = 0; r < regions; ++r)
        if (const int filament = only_filament(object.printing_region(r).config()); filament > 0)
            if (const auto colour = decode_color(config.filament_colour.get_at(filament - 1)); colour && (*colour)[3] < 0.99f)
                return;

    constexpr double        cover = 1., cover_over_darker = 2.5;
    std::vector<ExPolygons> outline(layers.size()), inside(layers.size());
    for (size_t k = 0; k < layers.size(); ++k) {
        ExPolygons whole;
        for (const LayerRegion *layerm : layers[k]->regions())
            append(whole, to_expolygons(layerm->slices.surfaces));
        outline[k] = offset_ex(whole, float(scale_(0.05)));
        inside[k]  = offset_ex(outline[k], -float(scale_(cover + 0.05)));
    }

    auto hidden = [&](size_t k, const ExPolygons &area, double cover) {
        size_t low = k, high = k;
        while (low > 0 && layers[k]->bottom_z() - layers[low]->bottom_z() < cover - EPSILON)
            --low;
        while (high + 1 < layers.size() && layers[high]->print_z - layers[k]->print_z < cover - EPSILON)
            ++high;
        if (layers[k]->bottom_z() - layers[low]->bottom_z() < cover - EPSILON || layers[high]->print_z - layers[k]->print_z < cover - EPSILON)
            return false;
        for (size_t j = low; j <= high; ++j)
            if (!diff_ex(area, j == k ? inside[j] : outline[j]).empty())
                return false;
        return true;
    };

    auto brightness = [&config](int filament) {
        const auto colour = decode_color(config.filament_colour.get_at(filament - 1));
        return colour ? 0.3 * (*colour)[0] + 0.59 * (*colour)[1] + 0.11 * (*colour)[2] : 0.5;
    };

    for (size_t k = 0; k < layers.size(); ++k) {
        std::map<int, ExPolygons> areas;
        for (size_t r = 0; r < regions; ++r)
            if (const Surfaces &slices = layers[k]->get_region(int(r))->slices.surfaces; !slices.empty())
                append(areas[only_filament(object.printing_region(r).config())], to_expolygons(slices));
        if (areas.size() < 2)
            continue;
        std::map<int, bool> buried;
        for (const auto &[filament, area] : areas)
            buried[filament] = filament > 0 && !config.filament_is_support.get_at(filament - 1) && !config.filament_soluble.get_at(filament - 1) &&
                               hidden(k, area, cover);
        std::map<int, int> becomes;
        for (const auto &[filament, inner] : areas) {
            if (!buried[filament])
                continue;
            const ExPolygons rim = diff_ex(offset_ex(inner, float(scale_(0.5))), inner);
            double           most = 0.;
            int              around = 0;
            for (const auto &[other, outer] : areas)
                if (const double touching = other == filament ? 0. : area(intersection_ex(rim, outer)); touching > most) {
                    most   = touching;
                    around = other;
                }
            if (around > 0 && !buried[around] && config.filament_type.get_at(around - 1) == config.filament_type.get_at(filament - 1) &&
                (brightness(around) > brightness(filament) - 0.1 || hidden(k, inner, cover_over_darker)))
                becomes[filament] = around;
        }
        for (size_t r = 0; r < regions; ++r) {
            LayerRegion &from   = *layers[k]->get_region(int(r));
            const auto   target = becomes.find(only_filament(from.region().config()));
            if (from.slices.empty() || target == becomes.end())
                continue;
            LayerRegion *into = nullptr;
            for (size_t t = 0; t < regions; ++t) {
                LayerRegion &other = *layers[k]->get_region(int(t));
                if (!other.slices.empty() && only_filament(other.region().config()) == target->second &&
                    differs_only_in_filament(from.region().config(), other.region().config()))
                    into = &other;
            }
            if (into == nullptr)
                continue;
            ExPolygons merged = to_expolygons(into->slices.surfaces);
            append(merged, to_expolygons(from.slices.surfaces));
            into->slices.set(closing_ex(merged, float(scale_(0.01))), stInternal);
            from.slices.clear();
        }
    }
}

} // namespace Slic3r
