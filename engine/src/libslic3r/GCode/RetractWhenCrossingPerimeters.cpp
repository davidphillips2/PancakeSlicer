#include "../ClipperUtils.hpp"
#include "../Geometry.hpp"
#include "../Layer.hpp"
#include "../Line.hpp"
#include "../Polyline.hpp"
#include "libslic3r/Surface.hpp"
#include <vector>
#include "libslic3r/AABBTreeIndirect.hpp"
#include <cstddef>
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/libslic3r.h"
#include <cassert>
#include "libslic3r/Polygon.hpp"

#include "RetractWhenCrossingPerimeters.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/SurfaceCollection.hpp"

namespace Slic3r {

static bool clear_of_outline(const Lines &travel, const Polygons &outline, double margin)
{
    const double margin_sqr = margin * margin;
    for (const Polygon &polygon : outline)
        for (const Line &edge : polygon.lines())
            for (const Line &line : travel)
                if (Geometry::segments_intersect(line.a, line.b, edge.a, edge.b) || line.distance_to_squared(edge.a) < margin_sqr ||
                    edge.distance_to_squared(line.a) < margin_sqr || edge.distance_to_squared(line.b) < margin_sqr)
                    return false;
    return true;
}

bool RetractWhenCrossingPerimeters::travel_inside_internal_regions(const Layer &layer, const Polyline &travel, double margin)
{
    if (m_layer != &layer) {
        m_layer = &layer;
        m_internal_islands.clear();
        m_aabbtree_internal_islands.clear();
        for (const LayerRegion *layerm : layer.regions())
            for (const Surface &surface : layerm->get_slices().surfaces)
                if (surface.is_internal())
                    m_internal_islands.emplace_back(&surface.expolygon);
        std::vector<AABBTreeIndirect::BoundingBoxWrapper> bboxes;
        bboxes.reserve(m_internal_islands.size());
        for (size_t i = 0; i < m_internal_islands.size(); ++ i)
            bboxes.emplace_back(i, get_extents(*m_internal_islands[i]));
        m_aabbtree_internal_islands.build_modify_input(bboxes);
    }

    BoundingBox           bbox_travel = get_extents(travel);
    AABBTree::BoundingBox bbox_travel_eigen{ bbox_travel.min, bbox_travel.max };
    int result = -1;
    bbox_travel.offset(SCALED_EPSILON + margin);
    AABBTreeIndirect::traverse(m_aabbtree_internal_islands, 
        [&bbox_travel_eigen](const AABBTree::Node &node) {
            return bbox_travel_eigen.intersects(node.bbox);
        },
        [&travel, &bbox_travel, &result, margin, &islands = m_internal_islands](const AABBTree::Node &node) {
            assert(node.is_leaf());
            assert(node.is_valid());
            Polygons clipped = ClipperUtils::clip_clipper_polygons_with_subject_bbox(*islands[node.idx], bbox_travel);
            if (diff_pl(travel, clipped).empty() && (margin <= 0. || clear_of_outline(travel.lines(), clipped, margin))) {
                result = int(node.idx);
                return false;
            }
            return true;
        });
    return result != -1;
}

bool RetractWhenCrossingPerimeters::travel_clear_of_slices(const Layer &layer, const Polyline &travel, double margin)
{
    const Lines lines = travel.lines();
    BoundingBox bbox  = get_extents(travel);
    bbox.offset(SCALED_EPSILON + margin);
    for (const ExPolygon &slice : layer.lslices)
        if (get_extents(slice).overlap(bbox) && !clear_of_outline(lines, ClipperUtils::clip_clipper_polygons_with_subject_bbox(slice, bbox), margin))
            return false;
    return true;
}

}
