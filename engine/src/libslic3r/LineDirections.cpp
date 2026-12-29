#include "LineDirections.hpp"

#include "ClipperUtils.hpp"
#include "Layer.hpp"
#include "Model.hpp"
#include "Nonplanar/CurvedTopsSurface.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <utility>
#include <vector>

namespace Slic3r {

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

std::vector<TurnedLines> turned_lines(const Layer &layer, const NonplanarSurface &surface)
{
    std::map<float, ExPolygons> seen;
    for (const Layer *home : layer.object()->layers()) {
        if (home->print_z < surface.stats.min.z - EPSILON || home->bottom_z() > surface.stats.max.z + EPSILON)
            continue;
        for (const TurnedLines &lines : home->turned_lines)
            append(seen[lines.angle], home->upper_layer ? diff_ex(lines.area, home->upper_layer->lslices_before_nonplanar) : lines.area);
    }
    std::vector<TurnedLines> turned;
    for (auto &[angle, area] : seen)
        turned.push_back({ angle, closing_ex(area, float(scale_(0.02))) });
    return turned;
}

std::vector<TurnedLines> split_by_direction(const std::vector<TurnedLines> &turned, ExPolygons area, float narrowest)
{
    const float              reach = 0.5f * narrowest;
    std::vector<TurnedLines> split{ { 0.f, std::move(area) } };
    for (const TurnedLines &lines : turned) {
        ExPolygons part = opening_ex(intersection_ex(split.front().area, lines.area), reach);
        if (part.empty())
            continue;
        const ExPolygons around = diff_ex(split.front().area, part);
        append(part, intersection_ex(diff_ex(around, opening_ex(around, reach)), offset_ex(part, 2.f * reach)));
        split.push_back({ lines.angle, union_ex(part) });
        split.front().area = diff_ex(split.front().area, split.back().area);
    }
    return split;
}

bool shows_colours_by_lines(const PrintObject &object)
{
    return object.config().colors_as_line_directions.value;
}

int printed_filament(const PrintObject &object, int filament)
{
    if (!shows_colours_by_lines(object))
        return filament;
    const ModelVolume *body = nullptr;
    for (const ModelVolume *volume : object.model_object()->volumes)
        if (volume->is_model_part() && (body == nullptr || volume->mesh().stats().volume > body->mesh().stats().volume))
            body = volume;
    const PrintConfig &config  = object.print()->config();
    const int          printed = body == nullptr ? filament : std::max(1, body->extruder_id());
    for (int f : { printed - 1, filament - 1 })
        if (config.filament_is_support.get_at(f) || config.filament_soluble.get_at(f))
            return filament;
    return config.filament_type.get_at(printed - 1) == config.filament_type.get_at(filament - 1) ? printed : filament;
}

std::vector<size_t> regions_printed_as(const PrintObject &object)
{
    const size_t        regions = object.all_regions().size();
    std::vector<size_t> becomes(regions);
    std::iota(becomes.begin(), becomes.end(), size_t(0));
    for (size_t r = 0; r < regions; ++r) {
        const PrintRegionConfig &own     = object.printing_region(r).config();
        const int                printed = printed_filament(object, own.outer_wall_filament_id);
        for (size_t t = 0; t < regions && printed != own.outer_wall_filament_id; ++t)
            if (const PrintRegionConfig &other = object.printing_region(t).config(); other.outer_wall_filament_id == printed && differs_only_in_filament(own, other)) {
                becomes[r] = t;
                break;
            }
    }
    return becomes;
}

void turn_colours_into_line_directions(PrintObject &object)
{
    const std::vector<size_t>            becomes = regions_printed_as(object);
    const LayerPtrs                     &layers  = object.layers();
    std::map<size_t, std::map<int, int>> colours;
    for (size_t r = 0; r < becomes.size(); ++r)
        if (becomes[r] != r && std::any_of(layers.begin(), layers.end(), [r](const Layer *layer) { return !layer->get_region(int(r))->slices.empty(); }))
            colours[becomes[r]][object.printing_region(r).config().outer_wall_filament_id] = 0;
    for (auto &[into, turns] : colours) {
        int turn = 0;
        for (auto &[filament, index] : turns)
            index = ++turn;
    }

    for (Layer *layer : layers) {
        layer->turned_lines.clear();
        for (size_t r = 0; r < becomes.size(); ++r) {
            LayerRegion &from = *layer->get_region(int(r));
            if (becomes[r] == r || from.slices.empty())
                continue;
            const std::map<int, int> &turns = colours[becomes[r]];
            ExPolygons                area  = to_expolygons(from.slices.surfaces);
            LayerRegion              &into  = *layer->get_region(int(becomes[r]));
            ExPolygons                whole = to_expolygons(into.slices.surfaces);
            append(whole, area);
            into.slices.set(closing_ex(whole, float(scale_(0.01))), stInternal);
            from.slices.clear();
            layer->turned_lines.push_back({ float(M_PI * turns.at(from.region().config().outer_wall_filament_id) / double(turns.size() + 1)), std::move(area) });
        }
    }
}

} // namespace Slic3r
