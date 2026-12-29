#include "LoopPile.hpp"

#include "ConformalShells.hpp"
#include "Wave.hpp"

#include "libslic3r/AABBTreeLines.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/Flow.hpp"
#include "libslic3r/I18N.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/libslic3r.h"

#include <boost/log/trivial.hpp>

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace Slic3r::Nonplanar {

namespace {

constexpr double MinReach = 2.;

using Outline = AABBTreeLines::LinesDistancer<Line>;

struct Ring
{
    std::vector<Vec2d>  points;
    std::vector<double> along;
    double              length = 0.;

    explicit Ring(const Polygon &polygon)
    {
        const size_t n     = polygon.points.size();
        size_t       start = 0;
        double       best  = -std::numeric_limits<double>::max();
        for (size_t i = 0; i < n; ++i)
            if (const double d = unscale(polygon.points[i]).dot(Vec2d(1., 0.37)); d > best)
                best = d, start = i;
        for (size_t i = 0; i <= n; ++i) {
            const Vec2d p = unscale(polygon.points[(start + i) % n]);
            if (!points.empty()) {
                const double step = (p - points.back()).norm();
                if (step < 1e-6)
                    continue;
                length += step;
            }
            points.emplace_back(p);
            along.emplace_back(length);
        }
    }

    Vec2d at(double s) const
    {
        s = std::fmod(s, length);
        if (s < 0.)
            s += length;
        const size_t i = std::clamp<size_t>(std::upper_bound(along.begin(), along.end(), s) - along.begin(), 1, points.size() - 1);
        return points[i - 1] + (points[i] - points[i - 1]) * ((s - along[i - 1]) / (along[i] - along[i - 1]));
    }
};

void collect_loops(ExtrusionEntityCollection &collection, std::vector<ExtrusionLoop *> &out)
{
    for (ExtrusionEntity *ee : collection.entities)
        if (auto *nested = dynamic_cast<ExtrusionEntityCollection *>(ee))
            collect_loops(*nested, out);
        else if (auto *loop = dynamic_cast<ExtrusionLoop *>(ee); loop != nullptr && !loop->paths.empty())
            out.emplace_back(loop);
}

bool inside(const ExPolygons &slices, const Vec2d &p)
{
    const Point q = Point::new_scale(p);
    return std::any_of(slices.begin(), slices.end(), [&q](const ExPolygon &e) { return e.contains(q); });
}

bool under_curved_top(const PrintObject &object, const Layer &layer, double reach)
{
    const double lo = layer.bottom_z() - reach, hi = layer.print_z;
    return std::any_of(object.conformal().patches.begin(), object.conformal().patches.end(),
                       [lo, hi](const ConformalPatch &patch) { return patch.z_min < hi && patch.z_max > lo; }) ||
           std::any_of(object.nonplanar_surfaces().begin(), object.nonplanar_surfaces().end(),
                       [lo, hi](const NonplanarSurface &surface) { return surface.stats.min.z < hi && surface.stats.max.z > lo; });
}

double clear_reach(const Outline &outline, const Vec2d &p, const Vec2d &n, double reach, double width)
{
    const Line ray(Point::new_scale(p + width * n), Point::new_scale(p + (reach + width) * n));
    for (const auto &hit : outline.intersections_with_line<false>(ray))
        reach = std::min(reach, 0.5 * (unscale(Point(hit.first)) - p).dot(n) - width);
    if (reach >= MinReach && unscale<double>(outline.distance_from_lines<false>(Point::new_scale(p + reach * n))) < width)
        return 0.;
    return reach;
}

size_t pile_on_loop(const Layer &layer, const Outline &outline, const Flow &flow, const PrintRegionConfig &config, bool staggered,
                    ExtrusionLoop &loop)
{
    const Polygon polygon = loop.polygon();
    if (polygon.points.size() < 3)
        return 0;
    const Ring   ring(polygon);
    const double pitch = std::max(0.5, config.loop_pile_pitch.value);
    const double width = loop.paths.front().width;
    if (ring.points.size() < 4 || ring.length < pitch)
        return 0;
    const double side = polygon.is_counter_clockwise() ? 1. : -1.;
    auto normal = [&ring, width, side](double s) {
        const Vec2d t = ring.at(s + width) - ring.at(s - width);
        return t.squaredNorm() < 1e-12 ? Vec2d(Vec2d::Zero()) : Vec2d(side * Vec2d(t.y(), -t.x()).normalized());
    };
    int votes = 0;
    for (int k = 0; k < 3; ++k)
        votes += inside(layer.lslices, ring.at(ring.length * k / 3.) + width * normal(ring.length * k / 3.)) ? 1 : -1;
    if (votes > 0)
        return 0;
    const size_t count = std::max<size_t>(1, size_t(std::lround(ring.length / pitch)));
    const double step  = ring.length / count;
    for (size_t i = 0; i < count; ++i) {
        const double s = (double(i) + (staggered ? 0.5 : 0.)) * step;
        const Vec2d  p = ring.at(s), n = normal(s);
        if (n.squaredNorm() < 0.5)
            continue;
        const double reach = clear_reach(outline, p, n, config.loop_pile_length.value, width);
        if (reach < MinReach)
            continue;
        ExtrusionPath path(erExternalPerimeter, flow.mm3_per_mm(), flow.width(), flow.height());
        for (const Vec2d &q : { ring.at(s - 0.5 * width), Vec2d(p + reach * n), ring.at(s + 0.5 * width) })
            path.polyline.points.emplace_back(Point3(Point::new_scale(q)));
        path.inset_idx = 0;
        loop.pile.emplace_back(std::move(path));
    }
    return loop.pile.size();
}

}

bool loop_pile_enabled(const PrintObject &object) { return loop_pile_reach(object) > 0.; }

double loop_pile_reach(const PrintObject &object)
{
    double reach = 0.;
    for (size_t region_id = 0; region_id < object.num_printing_regions(); ++region_id)
        if (const PrintRegionConfig &config = object.printing_region(region_id).config(); config.loop_pile.value)
            reach = std::max(reach, config.loop_pile_length.value);
    return reach;
}

std::string add_loop_pile(PrintObject &object)
{
    if (!loop_pile_enabled(object))
        return {};
    const LayerPtrs &layers = object.layers();
    std::vector<std::vector<std::vector<ExtrusionLoop *>>> loops(layers.size());
    for (size_t k = 0; k < layers.size(); ++k)
        for (LayerRegion *region : layers[k]->regions()) {
            collect_loops(region->perimeters, loops[k].emplace_back());
            for (ExtrusionLoop *loop : loops[k].back())
                loop->pile.clear();
        }
    const NonplanarMode mode = object.config().nonplanar_mode.value;
    if (object.print()->config().spiral_mode.value)
        return _u8L("skipped in spiral vase mode");
    if ((mode != NonplanarMode::Off && mode != NonplanarMode::Auto && !curved_tops_mode(mode)) || wave_enabled(object))
        return _u8L("needs flat layers—turn off curved layers");

    std::atomic<size_t> count{ 0 }, rows{ 0 };
    tbb::parallel_for(tbb::blocked_range<size_t>(0, layers.size()), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k) {
            const Layer &layer = *layers[k];
            Outline      outline;
            size_t       made = 0;
            for (size_t r = 0; r < layer.regions().size(); ++r) {
                const LayerRegion       &region = *layer.regions()[r];
                const PrintRegionConfig &config = region.region().config();
                const double             reach  = config.loop_pile_length.value;
                if (!config.loop_pile.value || layer.bottom_z() < reach - EPSILON || loops[k][r].empty())
                    continue;
                const size_t first = std::find_if(layers.begin(), layers.end(), [reach](const Layer *l) { return l->bottom_z() >= reach - EPSILON; }) -
                                     layers.begin();
                const size_t every = size_t(std::max(1, config.loop_pile_layer_interval.value));
                if ((k - first) % every != 0 || under_curved_top(object, layer, reach))
                    continue;
                if (outline.get_lines().empty())
                    outline = Outline(to_lines(layer.lslices));
                const Flow flow = region.bridging_flow(frExternalPerimeter, true);
                for (ExtrusionLoop *loop : loops[k][r]) {
                    const bool outer = std::any_of(loop->paths.begin(), loop->paths.end(), [](const ExtrusionPath &p) {
                        return p.role() == erExternalPerimeter || p.role() == erOverhangPerimeter;
                    });
                    if (outer && unscale<double>(outline.distance_from_lines<false>(loop->first_point())) <= loop->paths.front().width)
                        made += pile_on_loop(layer, outline, flow, config, (k - first) / every % 2 == 1, *loop);
                }
            }
            count += made;
            rows += made > 0 ? 1 : 0;
        }
    });
    BOOST_LOG_TRIVIAL(info) << "Loop pile: " << object.model_object()->name << " " << count << " loops on " << rows << " layers";
    return {};
}

}
