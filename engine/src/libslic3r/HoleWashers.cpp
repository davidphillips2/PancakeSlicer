#include "HoleWashers.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "RoundHoles.hpp"
#include "Surface.hpp"
#include "TriangleMesh.hpp"
#include "TriangleMeshSlicer.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <tbb/parallel_for.h>
#include <utility>
#include <vector>

namespace Slic3r {

Polygons washers_around_holes(const Layer &layer)
{
    Polygons washers;
    for (const ExPolygon &island : layer.lslices)
        for (Polygon hole : island.holes) {
            hole.make_counter_clockwise();
            const double area   = hole.area() * SCALING_FACTOR * SCALING_FACTOR;
            const double edge   = unscale<double>(hole.length());
            const double across = 2. * std::sqrt(area / PI);
            const bool   round  = 4. * PI * area > 0.75 * edge * edge;
            if (round && across > 1.5 && across < 12.)
                append(washers, offset(hole, float(scale_(0.5 + 0.4 * across))));
        }
    return washers;
}

void print_solid(LayerRegion &layerm, const ExPolygons &solid, bool join)
{
    Surfaces  surfaces, added;
    Surfaces &into = join ? added : surfaces;
    for (Surface &surface : layerm.fill_surfaces.surfaces) {
        if (surface.surface_type != stInternal) {
            surfaces.emplace_back(std::move(surface));
            continue;
        }
        for (ExPolygon &rest : diff_ex(ExPolygons{ surface.expolygon }, solid))
            surfaces.emplace_back(surface, std::move(rest));
        for (ExPolygon &ring : intersection_ex(ExPolygons{ surface.expolygon }, solid)) {
            into.emplace_back(surface, std::move(ring));
            into.back().surface_type = stInternalSolid;
        }
    }
    if (join && !added.empty()) {
        const Surface    like = added.front();
        ExPolygons       joined = to_expolygons(added);
        const ExPolygons around = offset_ex(joined, float(scale_(0.05)));
        surfaces.erase(std::remove_if(surfaces.begin(), surfaces.end(), [&](const Surface &surface) {
            if (surface.surface_type != stInternalSolid || surface.bridge_angle >= 0. || surface.thickness_layers != like.thickness_layers ||
                intersection_ex(ExPolygons{ surface.expolygon }, around).empty())
                return false;
            joined.emplace_back(surface.expolygon);
            return true;
        }), surfaces.end());
        added.clear();
        for (ExPolygon &part : union_safety_offset_ex(joined))
            added.emplace_back(like, std::move(part));
    }
    append(surfaces, std::move(added));
    layerm.fill_surfaces.surfaces = std::move(surfaces);
}

static std::vector<Polygons> washers_by_layer(const PrintObject &object, const std::vector<RoundHole> &holes)
{
    constexpr double         beyond = 1.;
    const auto               layers = object.layers();
    std::vector<Polygons>    upright(layers.size()), washers(layers.size());
    tbb::parallel_for(size_t(0), layers.size(), [&](size_t k) { upright[k] = washers_around_holes(*layers[k]); });
    std::vector<float>       zs;
    std::vector<ExPolygons>  slanted(layers.size());
    for (const Layer *layer : layers)
        zs.emplace_back(float(layer->slice_z));
    for (const RoundHole &hole : holes) {
        const Vec3d axis = (hole.to - hole.from).normalized();
        if (std::abs(axis.z()) > 0.999)
            continue;
        indexed_triangle_set washer = its_make_cylinder(1.8 * hole.radius + 0.5, (hole.to - hole.from).norm() + 2. * beyond, PI / 12.);
        its_transform(washer, Transform3d(Eigen::Translation3d(hole.from - beyond * axis) * Eigen::Quaterniond::FromTwoVectors(Vec3d::UnitZ(), axis)));
        const std::vector<ExPolygons> cuts = slice_mesh_ex(washer, zs);
        for (size_t k = 0; k < layers.size(); ++k)
            append(slanted[k], cuts[k]);
    }
    tbb::parallel_for(size_t(0), layers.size(), [&](size_t k) {
        washers[k] = to_polygons(slanted[k]);
        for (size_t j = k; j < layers.size() && layers[j]->slice_z < layers[k]->slice_z + beyond; ++j)
            append(washers[k], upright[j]);
        for (size_t j = k; j-- > 0 && layers[j]->slice_z > layers[k]->slice_z - beyond;)
            append(washers[k], upright[j]);
        washers[k] = union_(washers[k]);
    });
    return washers;
}

void reinforce_holes(PrintObject &object, bool flat_layers)
{
    const LayerPtrs &layers = object.layers();
    bool             wanted = false;
    for (size_t region_id = 0; region_id < object.num_printing_regions(); ++region_id)
        wanted |= object.printing_region(region_id).config().reinforce_holes.value;
    if (!wanted || object.print()->config().spiral_mode.value)
        return;
    const std::vector<Polygons> washers = washers_by_layer(object, flat_layers ? find_round_holes(object) : std::vector<RoundHole>());
    for (size_t k = 1; k < layers.size(); ++k) {
        if (washers[k].empty())
            continue;
        ExPolygons sparse_below;
        for (const LayerRegion *below : layers[k - 1]->regions())
            append(sparse_below, to_expolygons(below->fill_surfaces.filter_by_type(stInternal)));
        const ExPolygons solid_below = diff_ex(layers[k - 1]->lslices, sparse_below);
        for (LayerRegion *layerm : layers[k]->regions()) {
            if (!layerm->region().config().reinforce_holes.value)
                continue;
            ExPolygons sparse, solid;
            for (const Surface &surface : layerm->fill_surfaces.surfaces)
                (surface.surface_type == stInternal ? sparse : solid).emplace_back(surface.expolygon);
            const float line   = float(layerm->flow(frSolidInfill).scaled_spacing());
            ExPolygons  washer = intersection_ex(intersection_ex(sparse, washers[k]), offset_ex(solid_below, 0.5f * line));
            if (washer.empty())
                continue;
            append(solid, washer);
            print_solid(*layerm, intersection_ex(opening_ex(union_safety_offset_ex(solid), 0.45f * line), washer));
        }
    }
}

} // namespace Slic3r
