#include "ConflictChecker.hpp"
#include "libslic3r/PackedLayer.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/libslic3r.h"
#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"

#include <cstdint>
#include <cstdlib>
#include <cfloat>
#include <cassert>
#include <optional>
#include <cstddef>
#include <algorithm>
#include <tbb/parallel_for.h>

#include <boost/functional/hash.hpp>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <atomic>
#include <utility>
#include <vector>
#include "libslic3r/Model.hpp"

namespace Slic3r {

namespace RasterizationImpl {
using IndexPair = std::pair<int64_t, int64_t>;
using Grids     = std::vector<IndexPair>;

inline IndexPair point_map_grid_index(const Point &pt, int64_t xdist, int64_t ydist)
{
    auto x = pt.x() / xdist;
    auto y = pt.y() / ydist;
    return std::make_pair(x, y);
}

inline bool nearly_equal(const Point &p1, const Point &p2) { return std::abs(p1.x() - p2.x()) < SCALED_EPSILON && std::abs(p1.y() - p2.y()) < SCALED_EPSILON; }

inline Grids line_rasterization(const Line &line, int64_t xdist = scale_(1), int64_t ydist = scale_(1))
{
    Grids     res;
    Point     rayStart     = line.a;
    Point     rayEnd       = line.b;
    IndexPair currentVoxel = point_map_grid_index(rayStart, xdist, ydist);
    IndexPair firstVoxel   = currentVoxel;
    IndexPair lastVoxel    = point_map_grid_index(rayEnd, xdist, ydist);

    Point ray = rayEnd - rayStart;

    double stepX = ray.x() >= 0 ? 1 : -1;
    double stepY = ray.y() >= 0 ? 1 : -1;

    double nextVoxelBoundaryX = (currentVoxel.first + stepX) * xdist;
    double nextVoxelBoundaryY = (currentVoxel.second + stepY) * ydist;

    if (stepX < 0) { nextVoxelBoundaryX += xdist; }
    if (stepY < 0) { nextVoxelBoundaryY += ydist; }

    double tMaxX = ray.x() != 0 ? (nextVoxelBoundaryX - rayStart.x()) / ray.x() : DBL_MAX;
    double tMaxY = ray.y() != 0 ? (nextVoxelBoundaryY - rayStart.y()) / ray.y() : DBL_MAX;

    double tDeltaX = ray.x() != 0 ? static_cast<double>(xdist) / ray.x() * stepX : DBL_MAX;
    double tDeltaY = ray.y() != 0 ? static_cast<double>(ydist) / ray.y() * stepY : DBL_MAX;

    res.push_back(currentVoxel);

    double tx = tMaxX;
    double ty = tMaxY;

    while (lastVoxel != currentVoxel) {
        if (lastVoxel.first == currentVoxel.first) {
            for (int64_t i = currentVoxel.second; i != lastVoxel.second; i += (int64_t) stepY) {
                currentVoxel.second += (int64_t) stepY;
                res.push_back(currentVoxel);
            }
            break;
        }
        if (lastVoxel.second == currentVoxel.second) {
            for (int64_t i = currentVoxel.first; i != lastVoxel.first; i += (int64_t) stepX) {
                currentVoxel.first += (int64_t) stepX;
                res.push_back(currentVoxel);
            }
            break;
        }

        if (tx < ty) {
            currentVoxel.first += (int64_t) stepX;
            tx += tDeltaX;
        } else {
            currentVoxel.second += (int64_t) stepY;
            ty += tDeltaY;
        }
        res.push_back(currentVoxel);
        if (res.size() >= 100000) {
            assert(0);
        }
    }

    return res;
}
}

void LinesBucketQueue::emplace_back_bucket(ExtrusionLayers &&els, const void *objPtr, Point offset)
{
    auto oldSize = line_buckets.capacity();
    line_buckets.emplace_back(std::move(els), objPtr, offset);
    auto newSize = line_buckets.capacity();
    if (oldSize == newSize) {
        line_bucket_ptr_queue.push(&line_buckets.back());
    }
    else {
        decltype(line_bucket_ptr_queue) newQueue;
        for (LinesBucket &bucket : line_buckets) { newQueue.push(&bucket); }
        std::swap(line_bucket_ptr_queue, newQueue);
    }
}

float LinesBucketQueue::getCurrBottomZ()
{
    auto lowest = line_bucket_ptr_queue.top();
    line_bucket_ptr_queue.pop();
    float                      layerBottomZ = lowest->curBottomZ();
    std::vector<LinesBucket *> lowests;
    lowests.push_back(lowest);

    while (line_bucket_ptr_queue.empty() == false && std::abs(line_bucket_ptr_queue.top()->curBottomZ() - lowest->curBottomZ()) < EPSILON) {
        lowests.push_back(line_bucket_ptr_queue.top());
        line_bucket_ptr_queue.pop();
    }

    for (LinesBucket *bp : lowests) {
        float prevZ = bp->curBottomZ();
        bp->raise();
        if (bp->curBottomZ() == prevZ) continue;
        if (bp->valid()) { line_bucket_ptr_queue.push(bp); }
    }
    return layerBottomZ;
}

std::vector<LinesBucketSlice> LinesBucketQueue::getCurSlices() const
{
    std::vector<LinesBucketSlice> slices;
    for (const LinesBucket &bucket : line_buckets)
        if (bucket.valid()) {
            auto [begin, end] = bucket.curRange();
            slices.push_back({ &bucket, begin, end });
        }
    return slices;
}

ExtrusionLayers getExtrusionPathsFromLayer(const LayerRegionPtrs layerRegionPtrs)
{
    ExtrusionLayers perimeters;
    perimeters.resize(layerRegionPtrs.size());
    int i = 0;
    for (LayerRegion *regionPtr : layerRegionPtrs) {
        perimeters[i].layer    = regionPtr->layer();
        perimeters[i].bottom_z = regionPtr->layer()->bottom_z();
        perimeters[i].height   = regionPtr->layer()->height;
        perimeters[i].sources  = { &regionPtr->perimeters, &regionPtr->fills };
        ++i;
    }
    return perimeters;
}

ExtrusionLayer getExtrusionPathsFromSupportLayer(SupportLayer *supportLayer)
{
    ExtrusionLayer el;
    el.sources  = { &supportLayer->support_fills };
    el.layer    = supportLayer;
    el.bottom_z = supportLayer->bottom_z();
    el.height   = supportLayer->height;
    return el;
}

ObjectExtrusions getAllLayersExtrusionPathsFromObject(PrintObject *obj)
{
    ObjectExtrusions oe;

    for (auto layerPtr : obj->layers()) {
        auto perimeters = getExtrusionPathsFromLayer(layerPtr->regions());
        oe.perimeters.insert(oe.perimeters.end(), std::make_move_iterator(perimeters.begin()), std::make_move_iterator(perimeters.end()));
    }

    for (auto supportLayerPtr : obj->support_layers()) { oe.support.push_back(getExtrusionPathsFromSupportLayer(supportLayerPtr)); }

    return oe;
}

namespace {
struct CellBox
{
    int64_t min_x = std::numeric_limits<int64_t>::max(), min_y = std::numeric_limits<int64_t>::max();
    int64_t max_x = std::numeric_limits<int64_t>::min(), max_y = std::numeric_limits<int64_t>::min();

    void merge(const RasterizationImpl::IndexPair &cell)
    {
        min_x = std::min(min_x, cell.first);  max_x = std::max(max_x, cell.first);
        min_y = std::min(min_y, cell.second); max_y = std::max(max_y, cell.second);
    }
    bool overlaps(const CellBox &o) const { return min_x <= o.max_x && o.min_x <= max_x && min_y <= o.max_y && o.min_y <= max_y; }
};

RasterizationImpl::IndexPair cell_of(const Point &p) { return RasterizationImpl::point_map_grid_index(p, scale_(1), scale_(1)); }

LineWithIDs lines_near_other_objects(const std::vector<LinesBucketSlice> &slices)
{
    std::vector<CellBox> boxes(slices.size());
    for (size_t i = 0; i < slices.size(); ++i) {
        const Point &offset = slices[i].bucket->_offset;
        for (int k = slices[i].begin; k < slices[i].end; ++k) {
            const ExtrusionLayer &pile = slices[i].bucket->_piles[k];
            if (const PackedLayer *packed = pile.layer != nullptr ? pile.layer->packed() : nullptr; packed != nullptr) {
                if (packed->extruded_box.defined)
                    for (const Point &corner : { packed->extruded_box.min, packed->extruded_box.max })
                        boxes[i].merge(cell_of(Point(corner.x() + offset.x(), corner.y() + offset.y())));
                continue;
            }
            LinesBucketSlice::for_each_path(pile, [&box = boxes[i], &offset](const ExtrusionPath &path) {
                if (path.polyline.points.size() > 1)
                    for (const auto &p : path.polyline.points)
                        box.merge(cell_of(Point(p.x() + offset.x(), p.y() + offset.y())));
            });
        }
    }

    LineWithIDs          lines;
    std::vector<CellBox> others;
    for (size_t i = 0; i < slices.size(); ++i) {
        others.clear();
        for (size_t j = 0; j < slices.size(); ++j)
            if (slices[i].bucket->_id != slices[j].bucket->_id && boxes[i].overlaps(boxes[j]))
                others.push_back(boxes[j]);
        if (others.empty())
            continue;
        for (int k = slices[i].begin; k < slices[i].end; ++k) {
            const ExtrusionLayer      &pile = slices[i].bucket->_piles[k];
            std::optional<LoadedLayer> loaded;
            if (pile.layer != nullptr)
                loaded.emplace(*pile.layer, Layer::Paths);
            LinesBucketSlice::for_each_path(pile, [&](const ExtrusionPath &path) {
                Polyline polyline = path.polyline.to_polyline();
                polyline.translate(slices[i].bucket->_offset);
                for (const Line &line : polyline.lines()) {
                    CellBox box;
                    box.merge(cell_of(line.a));
                    box.merge(cell_of(line.b));
                    if (std::any_of(others.begin(), others.end(), [&box](const CellBox &other) { return box.overlaps(other); }))
                        lines.emplace_back(line, slices[i].bucket->_id, path.role());
                }
            });
        }
    }
    return lines;
}
}

ConflictComputeOpt ConflictChecker::find_inter_of_lines(const LineWithIDs &lines)
{
    using namespace RasterizationImpl;
    std::unordered_map<IndexPair, std::vector<int>, boost::hash<IndexPair>> indexToLine;

    for (int i = 0; i < lines.size(); ++i) {
        const LineWithID &l1      = lines[i];
        auto              indexes = line_rasterization(l1._line);
        for (auto index : indexes) {
            auto &possibleIntersectIdxs = indexToLine[index];
            for (auto possibleIntersectIdx : possibleIntersectIdxs) {
                const LineWithID &l2 = lines[possibleIntersectIdx];
                if (auto interRes = line_intersect(l1, l2); interRes.has_value()) { return interRes; }
            }
            possibleIntersectIdxs.push_back(i);
        }
    }
    return {};
}

ConflictResultOpt ConflictChecker::find_inter_of_lines_in_diff_objs(PrintObjectPtrs                      objs,
                                                                    std::optional<const FakeWipeTower *> wtdptr)
{
    if (objs.empty() && !wtdptr) { return {}; }
    
    size_t total_instances = 0;
    for (auto obj : objs) total_instances += obj->instances().size();
    if (total_instances <= 1 && !wtdptr) return {};

    LinesBucketQueue conflictQueue;

    if (wtdptr.has_value()) {
        ExtrusionLayers wtels = wtdptr.value()->getTrueExtrusionLayersFromWipeTower();
        conflictQueue.emplace_back_bucket(std::move(wtels), wtdptr.value(), {wtdptr.value()->plate_origin.x(), wtdptr.value()->plate_origin.y()});
    }
    for (PrintObject *obj : objs) {
        auto layers = getAllLayersExtrusionPathsFromObject(obj);
        const auto& instances = obj->instances();
        for (size_t inst_idx = 0; inst_idx < instances.size(); ++inst_idx) {
            const PrintInstance& inst = instances[inst_idx];
            const bool is_last_instance = inst_idx + 1 == instances.size();
            if (is_last_instance) {
                conflictQueue.emplace_back_bucket(std::move(layers.perimeters), &inst, inst.shift);
                conflictQueue.emplace_back_bucket(std::move(layers.support), &inst, inst.shift);
            } else {
                conflictQueue.emplace_back_bucket(ExtrusionLayers(layers.perimeters), &inst, inst.shift);
                conflictQueue.emplace_back_bucket(ExtrusionLayers(layers.support), &inst, inst.shift);
            }
        }
    }

    std::vector<std::vector<LinesBucketSlice>> layersSlices;
    std::vector<float>       bottomZs;
    while (conflictQueue.valid()) {
        layersSlices.push_back(conflictQueue.getCurSlices());
        float curBottomZ = conflictQueue.getCurrBottomZ();
        bottomZs.push_back(curBottomZ);
    }

    std::vector<ConflictComputeOpt> conflicts(layersSlices.size());
    std::atomic<size_t>             first{ layersSlices.size() };
    tbb::parallel_for(tbb::blocked_range<size_t>(0, layersSlices.size()), [&](tbb::blocked_range<size_t> range) {
        for (size_t i = range.begin(); i < range.end() && i < first; i++) {
            conflicts[i] = find_inter_of_lines(lines_near_other_objects(layersSlices[i]));
            if (conflicts[i].has_value()) {
                for (size_t lowest = first; i < lowest && !first.compare_exchange_weak(lowest, i);) {}
                break;
            }
        }
    });

    if (first < layersSlices.size()) {
        const void *ptr1           = conflicts[first]->_obj1;
        const void *ptr2           = conflicts[first]->_obj2;
        float       conflictPrintZ = bottomZs[first];
        if (wtdptr.has_value()) {
            const FakeWipeTower *wtdp = wtdptr.value();
            if (ptr1 == wtdp || ptr2 == wtdp) {
                if (ptr2 == wtdp) { std::swap(ptr1, ptr2); }
                const PrintInstance *inst2 = reinterpret_cast<const PrintInstance *>(ptr2);
                const PrintObject *obj2 = inst2->print_object;
                return std::make_optional<ConflictResult>("WipeTower", obj2->model_object()->name, conflictPrintZ, nullptr, inst2);
            }
        }
        
        const PrintInstance *inst1 = reinterpret_cast<const PrintInstance *>(ptr1);
        const PrintInstance *inst2 = reinterpret_cast<const PrintInstance *>(ptr2);
        const PrintObject *obj1 = inst1->print_object;
        const PrintObject *obj2 = inst2->print_object;
        return std::make_optional<ConflictResult>(obj1->model_object()->name, obj2->model_object()->name, conflictPrintZ, inst1, inst2);
    } else
        return {};
}

ConflictComputeOpt ConflictChecker::line_intersect(const LineWithID &l1, const LineWithID &l2)
{
    constexpr double SUPPORT_THRESHOLD = 100;
    constexpr double OTHER_THRESHOLD   = 0.01;
    if (l1._id == l2._id) { return {}; }
    double overlap_length = 0.;
    bool   overlap  = l1._line.overlap(l2._line, overlap_length);
    if (overlap && overlap_length > scaled(OTHER_THRESHOLD)) return std::make_optional<ConflictComputeResult>(l1._id, l2._id);
    Point inter;
    bool  intersect = l1._line.intersection(l2._line, &inter);

    if (intersect) {
        double dist1 = std::min(unscale(Point(l1._line.a - inter)).norm(), unscale(Point(l1._line.b - inter)).norm());
        double dist2 = std::min(unscale(Point(l2._line.a - inter)).norm(), unscale(Point(l2._line.b - inter)).norm());
        double dist  = std::min(dist1, dist2);
        ExtrusionRole r1        = l1._role;
        ExtrusionRole r2        = l2._role;
        bool          both_support = r1 == ExtrusionRole::erSupportMaterial || r1 == ExtrusionRole::erSupportMaterialInterface || r1 == ExtrusionRole::erSupportTransition;
        both_support = both_support && ( r2 == ExtrusionRole::erSupportMaterial || r2 == ExtrusionRole::erSupportMaterialInterface || r2 == ExtrusionRole::erSupportTransition);
        if (dist > (both_support ? SUPPORT_THRESHOLD:OTHER_THRESHOLD)) {
            return std::make_optional<ConflictComputeResult>(l1._id, l2._id);
        }
    }
    return {};
}

}