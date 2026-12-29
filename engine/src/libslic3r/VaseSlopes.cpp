#include "VaseSlopes.hpp"

#include "AABBTreeLines.hpp"
#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntity.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Polygon.hpp"
#include "Polyline.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "VariableWidth.hpp"
#include "Nonplanar/CurvedTopsSurface.hpp"
#include "Nonplanar/PatchTools.hpp"
#include "Nonplanar/WaveVase.hpp"
#include "libslic3r.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace Slic3r {

namespace {

constexpr double MaxRing   = 3.;
constexpr double MinLength = 2.;

struct WallNeed
{
    Points              points;
    std::vector<Vec2d>  inward;
    std::vector<double> thick;
    Polygons            open;
};

bool vase_slopes_enabled(const PrintObject &object)
{
    return object.config().vase_close_slopes.value && object.print()->config().spiral_mode.value && !Nonplanar::WaveVase::requested(object);
}

bool closes_slopes(const PrintObject &object)
{
    return vase_slopes_enabled(object) && !Nonplanar::vase_with_conformal_roof(object);
}

Polygon outline(const Layer &layer)
{
    Polygon out;
    for (const ExPolygon &island : layer.lslices)
        if (island.contour.size() > 2 && (out.empty() || island.contour.area() > out.area()))
            out = island.contour;
    return out;
}

double bead_width(const Layer &layer) { return layer.regions().front()->flow(frExternalPerimeter).width(); }

double widest_bead(const Layer &layer) { return 2. * layer.regions().front()->flow(frExternalPerimeter).nozzle_diameter(); }

Polygons open_inside(const PrintObject &object, size_t k)
{
    const auto       layers = object.layers();
    const double     width  = bead_width(*layers[k]);
    Polygons         open   = offset(outline(*layers[k]), -float(scale_(width)));
    for (size_t other : { k - 1, k + 1 })
        if (other < layers.size() && !open.empty())
            open = intersection(open, offset(outline(*layers[other]), -float(scale_(0.5 * width))));
    return open;
}

WallNeed wall_need(const PrintObject &object, size_t k, const Polygon &centre)
{
    WallNeed     need;
    const double width = bead_width(*object.layers()[k]);
    need.open          = open_inside(object, k);
    if (need.open.empty() || centre.size() < 3)
        return need;
    const AABBTreeLines::LinesDistancer<Line> edge(to_lines(need.open));

    const Points &corners = centre.points;
    const double  side    = centre.is_counter_clockwise() ? 1. : -1.;
    const size_t  n       = corners.size();
    auto normal = [&](size_t i) {
        const Vec2d d = (corners[(i + 1) % n] - corners[i]).cast<double>().normalized();
        return Vec2d(-side * d.y(), side * d.x());
    };
    auto thickness = [&](const Point &p, const Vec2d &a, const Vec2d &b) {
        const auto [distance, line, nearest] = edge.distance_from_lines_extra<false>(p);
        const Vec2d reach = nearest - p.cast<double>();
        return std::max(width, 0.5 * width + unscale<double>(std::max(reach.dot(a), reach.dot(b))));
    };
    for (size_t i = 0; i < n; ++i) {
        const Vec2d  before = normal((i + n - 1) % n), after = normal(i);
        const Point &a = corners[i], &b = corners[(i + 1) % n];
        need.points.emplace_back(a);
        need.inward.emplace_back((before + after) / std::max(0.5, 1. + before.dot(after)));
        need.thick.emplace_back(thickness(a, before, after));
        const double length = unscale<double>((b - a).cast<double>().norm());
        const int    parts  = int(std::ceil(length / 0.5));
        for (int j = 1; j < parts; ++j) {
            const Point p = a + ((b - a).cast<double>() * (double(j) / parts)).cast<coord_t>();
            need.points.emplace_back(p);
            need.inward.emplace_back(after);
            need.thick.emplace_back(thickness(p, after, after));
        }
    }
    return need;
}

LayerRegion *only_region(const Layer &layer)
{
    LayerRegion *found = nullptr;
    for (LayerRegion *region : layer.regions())
        if (!region->slices.empty()) {
            if (found != nullptr)
                return nullptr;
            found = region;
        }
    return found;
}

ExtrusionLoop *outer_loop(LayerRegion &region)
{
    ExtrusionLoop *found = nullptr;
    auto visit = [&found](auto &&self, ExtrusionEntityCollection &entities) -> void {
        for (ExtrusionEntity *entity : entities.entities)
            if (auto *children = dynamic_cast<ExtrusionEntityCollection *>(entity))
                self(self, *children);
            else if (auto *loop = dynamic_cast<ExtrusionLoop *>(entity); loop && loop->inset_idx == 0)
                found = loop;
    };
    visit(visit, region.perimeters);
    return found;
}

void widen(ExtrusionLoop &loop, const WallNeed &need, const Flow &flow, double widest, double least)
{
    const double width = flow.width();
    const size_t n     = need.points.size();
    if (n < 3)
        return;
    std::vector<double> thick(n);
    for (size_t i = 0; i < n; ++i)
        thick[i] = std::max({ width, least, need.thick[i] > MaxRing ? width : std::min(need.thick[i], widest) });
    if (*std::max_element(thick.begin(), thick.end()) < width + 0.02)
        return;
    std::vector<double> smooth(n);
    for (size_t i = 0; i < n; ++i)
        smooth[i] = std::max(thick[i], 0.5 * (thick[(i + n - 1) % n] + thick[(i + 1) % n]));

    ThickPolyline line;
    std::vector<double> kept;
    for (size_t i = 0; i < n; ++i) {
        const Point p = need.points[i] + (need.inward[i] * scale_(0.5 * (smooth[i] - width))).cast<coord_t>();
        if (!line.points.empty() && (p - line.points.back()).cast<double>().norm() < scale_(0.03))
            continue;
        line.points.emplace_back(p);
        kept.emplace_back(smooth[i]);
    }
    if (line.points.size() < 3)
        return;
    line.points.emplace_back(line.points.front());
    kept.emplace_back(kept.front());
    const double gap = flow.height() * (1. - 0.25 * PI);
    for (size_t i = 0; i + 1 < kept.size(); ++i) {
        line.width.emplace_back(scale_(kept[i] - gap));
        line.width.emplace_back(scale_(kept[i + 1] - gap));
    }
    std::vector<ExtrusionEntity *> out;
    variable_width({ line }, erExternalPerimeter, flow, out);
    if (out.size() == 1 && out.front()->is_loop()) {
        ExtrusionPaths &paths = static_cast<ExtrusionLoop *>(out.front())->paths;
        for (ExtrusionPath &path : paths) {
            path.source_layer_id   = loop.paths.front().source_layer_id;
            path.source_surface_id = loop.paths.front().source_surface_id;
            path.source_path_id    = loop.paths.front().source_path_id;
        }
        loop.paths = std::move(paths);
    }
    for (ExtrusionEntity *entity : out)
        delete entity;
}

void fill_overhangs(ExtrusionEntityCollection &entities, const LayerRegion &region)
{
    for (ExtrusionEntity *entity : entities.entities)
        if (auto *children = dynamic_cast<ExtrusionEntityCollection *>(entity))
            fill_overhangs(*children, region);
        else if (auto *loop = dynamic_cast<ExtrusionLoop *>(entity))
            for (ExtrusionPath &path : loop->paths)
                if (const Flow flow = region.flow(loop->inset_idx == 0 ? frExternalPerimeter : frPerimeter);
                    path.role() == erOverhangPerimeter && path.mm3_per_mm < flow.mm3_per_mm()) {
                    path.mm3_per_mm = flow.mm3_per_mm();
                    path.width      = flow.width();
                    path.height     = flow.height();
                }
}

bool shrinks(const PrintObject &object, size_t k)
{
    const auto layers = object.layers();
    auto need = [&](size_t other) {
        return other < layers.size() ? area(diff(offset(outline(*layers[k]), -float(scale_(bead_width(*layers[k])))), offset(outline(*layers[other]), 0.f))) : 0.;
    };
    return need(k + 1) > need(k - 1);
}

void keep_needed_rings(ExtrusionEntityCollection &walls, const Polygons &keep_out, bool outside_first)
{
    std::vector<std::pair<int, ExtrusionEntity *>> kept;
    for (ExtrusionEntity *entity : walls.entities) {
        auto *loop = dynamic_cast<ExtrusionLoop *>(entity);
        if (loop == nullptr || loop->inset_idx == 0) {
            kept.emplace_back(0, entity);
            continue;
        }
        ExtrusionPaths pieces;
        double         length = 0.;
        for (const ExtrusionPath &path : loop->paths)
            for (Polyline &piece : diff_pl({ path.polyline.to_polyline() }, keep_out)) {
                length += piece.length();
                pieces.emplace_back(path);
                pieces.back().polyline = Polyline3(piece);
            }
        const int depth = loop->inset_idx;
        if (length > loop->length() - scale_(0.1)) {
            kept.emplace_back(depth, entity);
            continue;
        }
        for (ExtrusionPath &piece : pieces)
            if (piece.length() > scale_(1.)) {
                piece.inset_idx = depth;
                kept.emplace_back(depth, new ExtrusionPath(std::move(piece)));
            }
        delete entity;
    }
    std::stable_sort(kept.begin(), kept.end(), [outside_first](const auto &a, const auto &b) {
        return outside_first ? a.first < b.first : a.first > b.first;
    });
    walls.entities.clear();
    for (auto &[depth, entity] : kept)
        walls.entities.emplace_back(entity);
}

} // namespace

bool meets_curved_top(const Layer &layer)
{
    const PrintObject &object = *layer.object();
    const double       reach  = (curved_top_layers(object) + 2) * layer.height;
    for (const NonplanarSurface &surface : object.nonplanar_surfaces())
        if (layer.slice_z > surface.stats.min.z - reach && layer.slice_z < surface.stats.max.z + layer.height)
            return true;
    return false;
}

void plan_vase_slopes(PrintObject &object)
{
    if (!closes_slopes(object))
        return;
    tbb::parallel_for(tbb::blocked_range<size_t>(0, object.layers().size()), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k) {
            Layer       &layer = *object.layers()[k];
            LayerRegion *only  = only_region(layer);
            if (only == nullptr)
                continue;
            LayerRegion &region = *only;
            int          extra  = 0;
            if (k >= size_t(region.region().config().bottom_shell_layers.value) && !meets_curved_top(layer)) {
                const double   width = bead_width(layer), limit = widest_bead(layer) + 0.25 * width;
                const Polygons centre = offset(outline(layer), -float(scale_(0.5 * width)));
                double         length = 0., thickest = 0.;
                for (const Polygon &loop : centre) {
                    const WallNeed need = wall_need(object, k, loop);
                    for (size_t i = 0; i < need.points.size(); ++i)
                        if (need.thick[i] > limit && need.thick[i] < MaxRing) {
                            length += unscale<double>((need.points[(i + 1) % need.points.size()] - need.points[i]).cast<double>().norm());
                            thickest = std::max(thickest, need.thick[i]);
                        }
                }
                if (length > MinLength)
                    extra = int(std::ceil((thickest - width) / unscale<double>(region.flow(frPerimeter).scaled_spacing()) - 0.1));
            }
            for (Surface &surface : region.slices.surfaces)
                surface.extra_perimeters = (unsigned short) extra;
        }
    });
}

void close_vase_slopes(PrintObject &object)
{
    if (!object.print()->config().spiral_mode.value || Nonplanar::WaveVase::requested(object))
        return;
    const bool slopes = closes_slopes(object);
    tbb::parallel_for(tbb::blocked_range<size_t>(0, object.layers().size()), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k) {
            Layer       &layer = *object.layers()[k];
            LayerRegion *only  = only_region(layer);
            if (only == nullptr || meets_curved_top(layer))
                continue;
            LayerRegion &region = *only;
            if (slopes)
                fill_overhangs(region.perimeters, region);
            const size_t floor = size_t(region.region().config().bottom_shell_layers.value);
            if (k < floor || region.slices.surfaces.empty())
                continue;
            const bool   foot   = floor > 0 && region.region().config().seal_floor_edges.value;
            const double widest = widest_bead(layer);
            const double least  = foot ? widest - 0.1 * double(k - floor) : 0.;
            if (!slopes && least < bead_width(layer))
                continue;
            if (region.slices.surfaces.front().extra_perimeters == 0) {
                if (ExtrusionLoop *loop = outer_loop(region); loop && region.perimeters.items_count() == 1)
                    widen(*loop, wall_need(object, k, loop->polygon()), region.flow(frExternalPerimeter), slopes ? widest : 0., least);
                continue;
            }
            const Polygons keep_out = offset(open_inside(object, k), -float(0.5 * region.flow(frPerimeter).scaled_spacing()));
            for (ExtrusionEntity *island : region.perimeters.entities)
                if (auto *walls = dynamic_cast<ExtrusionEntityCollection *>(island))
                    keep_needed_rings(*walls, keep_out, shrinks(object, k));
        }
    });
}

VaseEnds vase_ends(const Layer &layer)
{
    const size_t floor = layer.object()->layers().front()->id() + size_t(layer.regions().front()->region().config().bottom_shell_layers.value);
    auto spirals = [floor](const Layer *other) {
        size_t loops = 0;
        if (other != nullptr && other->id() >= floor)
            for (const LayerRegion *region : other->regions())
                loops += region->perimeters.items_count();
        return loops == 1;
    };
    if (!vase_slopes_enabled(*layer.object()) || layer.upper_layer == nullptr || meets_curved_top(layer) || spirals(layer.upper_layer))
        return VaseEnds::Open;
    return spirals(layer.lower_layer) ? VaseEnds::Level : VaseEnds::Flat;
}

} // namespace Slic3r
