#include "CoolingShare.hpp"

#include <algorithm>
#include <cmath>

#include "../ClipperUtils.hpp"
#include "../ExtrusionEntityCollection.hpp"
#include "../Layer.hpp"

namespace Slic3r {

namespace {

constexpr double full_wait_thickness = 2.5;
constexpr double open_hole_width     = 5.;
constexpr double small_section       = 8.;
constexpr double steep_step          = 0.7;

bool hangs(const ExtrusionEntity &entity)
{
    if (const auto *collection = dynamic_cast<const ExtrusionEntityCollection *>(&entity))
        return std::any_of(collection->entities.begin(), collection->entities.end(), [](const ExtrusionEntity *e) { return hangs(*e); });
    if (const auto *loop = dynamic_cast<const ExtrusionLoop *>(&entity))
        return std::any_of(loop->paths.begin(), loop->paths.end(), [](const ExtrusionPath &p) { return is_bridge(p.role()); });
    if (const auto *paths = dynamic_cast<const ExtrusionMultiPath *>(&entity))
        return std::any_of(paths->paths.begin(), paths->paths.end(), [](const ExtrusionPath &p) { return is_bridge(p.role()); });
    return is_bridge(entity.role());
}

double outline_in_air(const ExPolygon &island)
{
    double length = unscaled(island.contour.length());
    for (const Polygon &hole : island.holes)
        if (const Point size = get_extents(hole).size(); unscaled(std::min(size.x(), size.y())) >= open_hole_width)
            length += 0.5 * unscaled(hole.length());
    return length;
}

double wait_share(const ExPolygon &section, double density)
{
    const double plastic = density * section.area() * SCALING_FACTOR * SCALING_FACTOR;
    return std::min(1., std::pow(plastic / (outline_in_air(section) * full_wait_thickness), 0.25));
}

double island_share(const ExPolygon &island, double plastic_area)
{
    const Point  size    = get_extents(island.contour).size();
    const double span    = unscaled(std::max(size.x(), size.y()));
    const double density = plastic_area / (island.area() * SCALING_FACTOR * SCALING_FACTOR);
    double       share   = wait_share(island, density);
    for (const double radius : { 1., 2., 4. })
        if (share < 1.)
            for (const ExPolygon &thick : opening_ex({ island }, float(scale_(radius))))
                share = std::max(share, wait_share(thick, density));
    return 1. - std::clamp(span / small_section - 1., 0., 1.) * (1. - share);
}

double layer_share(const Layer &layer)
{
    if (layer.lower_layer == nullptr)
        return 1.;
    const ExPolygons  &islands = layer.lslices;
    std::vector<double> volume(islands.size(), 0.);
    std::vector<BoundingBox> boxes;
    for (const ExPolygon &island : islands)
        boxes.emplace_back(get_extents(island));
    for (const LayerRegion *region : layer.regions())
        for (const ExtrusionEntityCollection *part : { &region->perimeters, &region->fills })
            for (const ExtrusionEntity *entity : part->entities) {
                if (hangs(*entity))
                    return 1.;
                const Point start = entity->first_point();
                size_t      home  = 0;
                while (home < islands.size() && !(boxes[home].contains(start) && islands[home].contains(start)))
                    ++home;
                if (home == islands.size())
                    return 1.;
                volume[home] += entity->total_volume();
            }
    if (!opening_ex(diff_ex(islands, offset_ex(layer.lower_layer->lslices, float(scale_(steep_step * layer.height)))), float(scale_(0.05))).empty())
        return 1.;
    double share = 0.;
    for (size_t i = 0; i < islands.size(); ++i)
        share = std::max(share, island_share(islands[i], volume[i] / layer.height));
    return share;
}

}

double cooling_share(const std::vector<const Layer *> &layers)
{
    double share = 0.;
    for (const Layer *layer : layers)
        if (share < 1.)
            share = std::max(share, layer_share(*layer));
    return share > 0. ? share : 1.;
}

}
