#include "BridgeEnds.hpp"

#include "Algorithm/LineSplit.hpp"
#include "BoundingBox.hpp"
#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <utility>

#include <tbb/parallel_for.h>
#include <tbb/task_arena.h>

namespace Slic3r {

Polygons outlines_near(const Layer &layer, const BoundingBox &box)
{
    Polygons   out;
    const bool known = layer.lslices_bboxes.size() == layer.lslices.size();
    for (size_t i = 0; i < layer.lslices.size(); ++i)
        if (box.overlap(known ? layer.lslices_bboxes[i] : get_extents(layer.lslices[i])))
            append(out, ClipperUtils::clip_clipper_polygons_with_subject_bbox(layer.lslices[i], box));
    return out;
}

static ExPolygons solid_below(const Layer &layer, const ExPolygon &area, float reach)
{
    const BoundingBox box = get_extents(area).inflated(SCALED_EPSILON);
    ExPolygons        hollow;
    for (const LayerRegion *below : layer.lower_layer->regions())
        for (const Surface &surface : below->fill_surfaces.surfaces)
            if ((surface.surface_type == stInternal || surface.surface_type == stInternalVoid || surface.is_bridge()) && box.overlap(get_extents(surface.expolygon)))
                hollow.emplace_back(surface.expolygon);
    return intersection_ex(offset_ex(intersection_ex(diff_ex(ExPolygons{ area }, hollow), outlines_near(*layer.lower_layer, box)), reach), ExPolygons{ area });
}

void fit_supported_bridge_lines(const Layer &layer, const ExPolygon &area, double spacing, ExtrusionEntity *lines)
{
    auto *collection = dynamic_cast<ExtrusionEntityCollection *>(lines);
    if (layer.lower_layer == nullptr || collection == nullptr)
        return;
    const ExPolygons solid = solid_below(layer, area, float(scale_(0.5 * spacing)));
    if (solid.empty())
        return;
    const double fit = spacing * layer.height;
    auto fit_line = [&](size_t idx) {
        ExtrusionEntity *&entity = collection->entities[idx];
        auto             *path   = dynamic_cast<ExtrusionPath *>(entity);
        if (path == nullptr || path->height < layer.height + EPSILON || path->mm3_per_mm <= fit)
            return;
        const Algorithm::SplittedLine split = Algorithm::split_line(path->polyline.to_polyline().points, solid, false);
        std::vector<std::pair<bool, Points>> runs;
        for (size_t i = 0; i + 1 < split.size(); ++i) {
            if (runs.empty() || runs.back().first != split[i].clipped)
                runs.push_back({ split[i].clipped, { split[i].p } });
            runs.back().second.emplace_back(split[i + 1].p);
        }
        ExtrusionPaths pieces;
        for (auto &[supported, points] : runs) {
            Polyline piece(std::move(points));
            piece.remove_duplicate_points();
            if (piece.size() < 2)
                continue;
            supported = supported && piece.length() > scale_(0.5);
            if (!pieces.empty() && (pieces.back().mm3_per_mm < path->mm3_per_mm) == supported) {
                pieces.back().polyline.append(Polyline3(piece));
                continue;
            }
            pieces.emplace_back(*path);
            pieces.back().polyline = Polyline3(piece);
            if (supported) {
                pieces.back().mm3_per_mm = fit;
                pieces.back().height     = float(layer.height);
                pieces.back().width      = Flow::rounded_rectangle_extrusion_width_from_spacing(float(spacing), float(layer.height));
            }
        }
        if (pieces.empty() || (pieces.size() == 1 && pieces.front().mm3_per_mm == path->mm3_per_mm))
            return;
        auto *joined = new ExtrusionMultiPath(std::move(pieces));
        if (!path->can_reverse())
            joined->set_reverse();
        delete path;
        entity = joined;
    };
    tbb::this_task_arena::isolate([&]() { tbb::parallel_for(size_t(0), collection->entities.size(), fit_line); });
}

} // namespace Slic3r
