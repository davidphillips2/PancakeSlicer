#include "WallStrips.hpp"

#include "AABBTreeLines.hpp"
#include "ClipperUtils.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <boost/log/trivial.hpp>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace Slic3r {

namespace {

constexpr double LeastLevel    = 0.35;
constexpr double MostLevel     = 0.85;
constexpr double ShortestStrip = 6.;
constexpr double BudgetShare   = 0.08;
constexpr double MostOverlap   = 0.5;
constexpr int    BudgetLayers  = 48;
constexpr int    BudgetSteps   = 7;

template<class F> void each(int count, const F &use)
{
    tbb::parallel_for(tbb::blocked_range<int>(0, count), [&use](const tbb::blocked_range<int> &range) {
        for (int i = range.begin(); i < range.end(); ++i)
            use(i);
    });
}

double cubic(const ExPolygons &area_of, double height) { return area(area_of) * sqr(SCALING_FACTOR) * height; }

struct Room
{
    LayerRegion            *layerm;
    double                  line;
    std::vector<ExPolygons> rings;
};

std::vector<Room> rooms_of(Layer &layer, int pairs, ExPolygons &inside)
{
    std::vector<Room> out;
    for (LayerRegion *layerm : layer.regions())
        append(inside, layerm->fill_no_overlap_expolygons);
    if (inside.empty())
        return out;
    inside = union_safety_offset_ex(inside);
    for (LayerRegion *layerm : layer.regions()) {
        if (!why_no_wall_strips(layerm->region().config()).empty())
            continue;
        const ExPolygons sparse = to_expolygons(layerm->fill_surfaces.filter_by_type(stInternal));
        if (sparse.empty())
            continue;
        const double line = layerm->flow(frPerimeter).scaled_spacing();
        out.push_back({ layerm, line, strip_rings(inside, line, pairs) });
        for (ExPolygons &ring : out.back().rings)
            ring = intersection_ex(ring, sparse);
    }
    return out;
}

void take_from_infill(LayerRegion &layerm, const ExPolygons &band, const ExPolygons &inside, double line)
{
    const float overlap = float(std::clamp(layerm.region().config().infill_wall_overlap.get_abs_value(line), 0., MostOverlap * line));
    ExPolygons  cut     = band;
    append(cut, diff_ex(offset_ex(band, float(2. * line)), inside));
    cut = offset_ex(union_safety_offset_ex(cut), -overlap);
    append(cut, diff_ex(offset_ex(band, float(line)), inside));
    cut = union_ex(cut);
    Surfaces kept;
    for (Surface &surface : layerm.fill_surfaces.surfaces)
        if (surface.surface_type != stInternal)
            kept.emplace_back(std::move(surface));
        else
            for (ExPolygon &rest : opening_ex(diff_ex(ExPolygons{ surface.expolygon }, cut), 0.3f * float(line)))
                kept.emplace_back(surface, std::move(rest));
    layerm.fill_surfaces.surfaces = std::move(kept);
}

double away_from_wall(const Polyline &line, double from, double to, const AABBTreeLines::LinesDistancer<Line> &wall)
{
    constexpr int Looks  = 5;
    const double  length = line.length();
    double        sum = 0., walked = 0.;
    int           look = 0;
    for (size_t i = 1; i < line.points.size() && look < Looks; ++i) {
        const Vec2d  a = line.points[i - 1].cast<double>(), b = line.points[i].cast<double>();
        const double size = (b - a).norm();
        for (; look < Looks; ++look) {
            const double at = length * (from + (to - from) * (look + 0.5) / Looks);
            if (at > walked + size && i + 1 < line.points.size())
                break;
            sum += wall.distance_from_lines<false>(Point((a + (b - a) * std::clamp((at - walked) / std::max(size, 1.), 0., 1.)).cast<coord_t>()));
        }
        walked += size;
    }
    return sum / Looks;
}

}

int strip_pairs(const PrintObjectConfig &config) { return std::clamp(config.adaptive_stress_walls.value, 0, 6) / 2; }

std::string why_no_wall_strips(const PrintRegionConfig &config)
{
    if (config.wall_loops.value < 2)
        return "it needs at least 2 walls";
    if (config.is_infill_first.value)
        return "the infill is printed before the walls";
    if (config.sparse_infill_density.value <= 0. || config.sparse_infill_pattern.value == ipLightning)
        return "there is no infill next to the walls to hold them";
    if (config.sparse_infill_density.value >= 100.)
        return "the infill is already solid";
    return {};
}

std::string why_no_wall_strips(const PrintObject &object)
{
    if (object.print()->config().spiral_mode.value)
        return "it does not work in vase mode";
    std::string first;
    for (size_t r = 0; r < object.num_printing_regions(); ++r) {
        const std::string why = why_no_wall_strips(object.printing_region(r).config());
        if (why.empty())
            return {};
        if (first.empty())
            first = why;
    }
    return first;
}

std::vector<ExPolygons> strip_rings(const ExPolygons &inside, double line, int pairs)
{
    std::vector<ExPolygons> out;
    ExPolygons              left = inside;
    for (int p = 0; p < pairs; ++p) {
        ExPolygons deeper = offset_ex(inside, float(-2. * line * (p + 1)));
        out.emplace_back(diff_ex(left, deeper));
        left = std::move(deeper);
    }
    return out;
}

std::vector<float> strip_levels(int pairs, double raise)
{
    const double       low = LeastLevel + raise * (1. - LeastLevel), high = MostLevel + raise * (1. - MostLevel);
    std::vector<float> out;
    for (int p = 0; p < pairs; ++p)
        out.emplace_back(float(low + (high - low) * (2. * p + 1.) / (2. * pairs)));
    return out;
}

double raise_for_budget(const std::vector<StripRoom> &rooms, const StressMask &mask, int pairs, double plastic)
{
    const auto added = [&](double raise) {
        const std::vector<float> levels = strip_levels(pairs, raise);
        std::vector<double>      sums(rooms.size(), 0.);
        each(int(rooms.size()), [&](int i) {
            const StripRoom &room = rooms[size_t(i)];
            for (int p = 0; p < pairs; ++p)
                if (!room.rings[size_t(p)].empty())
                    if (const Polygons wanted = mask(room.z, levels[size_t(p)]); !wanted.empty())
                        sums[size_t(i)] += cubic(intersection_ex(room.rings[size_t(p)], wanted), room.thick);
        });
        return std::accumulate(sums.begin(), sums.end(), 0.);
    };
    const double most = BudgetShare * plastic;
    if (added(0.) <= most)
        return 0.;
    double low = 0., high = 1.;
    for (int step = 0; step < BudgetSteps; ++step) {
        const double middle = 0.5 * (low + high);
        (added(middle) <= most ? high : low) = middle;
    }
    return high;
}

void plan_wall_strips(PrintObject &object, const StressMask &mask, bool capped)
{
    const auto  layers = object.layers();
    const int   count  = int(layers.size()), pairs = strip_pairs(object.config());
    const auto  check  = [&object] {
        if (object.print()->canceled())
            throw CanceledException();
    };
    std::vector<std::vector<Room>> rooms(static_cast<size_t>(count));
    std::vector<ExPolygons>        inside(rooms.size());
    each(count, [&](int k) { rooms[size_t(k)] = rooms_of(*layers[k], pairs, inside[size_t(k)]); });
    check();

    double raise = 0.;
    if (capped) {
        const int              stride = std::max(1, count / BudgetLayers);
        double                 plastic = 0.;
        std::vector<StripRoom> looks;
        for (int k = 0; k < count; ++k) {
            const Layer &layer = *layers[k];
            plastic += cubic(layer.lslices, layer.height);
            for (const LayerRegion *layerm : layer.regions())
                plastic -= cubic(to_expolygons(layerm->fill_surfaces.filter_by_type(stInternal)), layer.height * (1. - 0.01 * layerm->region().config().sparse_infill_density.value));
            if (k % stride == stride / 2)
                for (const Room &room : rooms[size_t(k)])
                    looks.push_back({ layer.print_z - 0.5 * layer.height, stride * layer.height * (1. - 0.01 * room.layerm->region().config().sparse_infill_density.value), room.rings });
        }
        raise = raise_for_budget(looks, mask, pairs, plastic);
        check();
    }

    const std::vector<float>           levels = strip_levels(pairs, raise);
    std::vector<std::vector<Polygons>> wanted(rooms.size(), std::vector<Polygons>(static_cast<size_t>(pairs)));
    each(count, [&](int k) {
        for (int p = 0; p < pairs; ++p)
            wanted[size_t(k)][size_t(p)] = mask(layers[k]->print_z - 0.5 * layers[k]->height, levels[size_t(p)]);
    });
    check();

    std::vector<double> plastic(rooms.size(), 0.);
    each(count, [&](int k) {
        const Layer &layer = *layers[k];
        for (Room &room : rooms[size_t(k)]) {
            const double line = room.line;
            ExPolygons   band;
            for (int p = 0; p < pairs; ++p) {
                Polygons area = wanted[size_t(k)][size_t(p)];
                for (int q = p + 1; q < pairs; ++q)
                    for (int way : { -1, 1 })
                        for (int j = k + way; j >= 0 && j < count && std::abs(layers[j]->print_z - layer.print_z) <= (q - p) * 2. * unscale<double>(line); j += way)
                            append(area, wanted[size_t(j)][size_t(q)]);
                if (area.empty())
                    break;
                ExPolygons       strip = opening_ex(intersection_ex(room.rings[size_t(p)], union_(area)), float(0.95 * line));
                const ExPolygons near  = p > 0 ? offset_ex(band, float(0.2 * line)) : ExPolygons();
                strip.erase(std::remove_if(strip.begin(), strip.end(), [&](const ExPolygon &piece) {
                    return piece.area() < 2. * line * scale_(ShortestStrip) || (p > 0 && intersection_ex(ExPolygons{ piece }, near).empty());
                }), strip.end());
                if (strip.empty())
                    break;
                append(band, strip);
                room.layerm->wall_strips.emplace_back(std::move(strip));
            }
            if (band.empty())
                continue;
            plastic[size_t(k)] += cubic(band, layer.height);
            take_from_infill(*room.layerm, band, inside[size_t(k)], line);
        }
    });
    BOOST_LOG_TRIVIAL(info) << "Stress walls " << object.model_object()->name << ": " << std::accumulate(plastic.begin(), plastic.end(), 0.) << " mm3"
                            << (raise > 0. ? ", held to the plastic budget" : "");
}

void print_wall_strips(Layer &layer)
{
    if (std::all_of(layer.regions().begin(), layer.regions().end(), [](const LayerRegion *layerm) { return layerm->wall_strips.empty(); }))
        return;
    Lines wall;
    for (const LayerRegion *layerm : layer.regions())
        append(wall, to_lines(layerm->fill_no_overlap_expolygons));
    const AABBTreeLines::LinesDistancer<Line> edge(std::move(wall));
    for (LayerRegion *layerm : layer.regions()) {
        const Flow flow = layerm->flow(frPerimeter);
        for (const ExPolygons &strips : layerm->wall_strips)
            for (const ExPolygon &piece : strips) {
                std::vector<std::pair<double, Polyline>> loops;
                for (const Polygon &loop : to_polygons(offset_ex(piece, -0.5f * float(flow.scaled_spacing())))) {
                    const Vec2d middle = loop.centroid().cast<double>();
                    const auto  far    = std::max_element(loop.points.begin(), loop.points.end(), [&middle](const Point &a, const Point &b) {
                        return (a.cast<double>() - middle).squaredNorm() < (b.cast<double>() - middle).squaredNorm();
                    });
                    Polyline     line  = loop.split_at_index(int(far - loop.points.begin()));
                    const double first = away_from_wall(line, 0., 0.5, edge), second = away_from_wall(line, 0.5, 1., edge);
                    if (second < first)
                        line.reverse();
                    loops.emplace_back(0.5 * (first + second), std::move(line));
                }
                if (loops.empty())
                    continue;
                std::stable_sort(loops.begin(), loops.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
                auto *group    = new ExtrusionEntityCollection();
                group->no_sort = true;
                for (auto &[away, line] : loops) {
                    auto *path     = new ExtrusionPath(erPerimeter, flow.mm3_per_mm(), flow.width(), flow.height());
                    path->polyline = Polyline3(std::move(line));
                    group->entities.emplace_back(path);
                }
                layerm->fills.entities.emplace_back(group);
            }
    }
}

bool is_wall_strip(const ExtrusionEntity &entity)
{
    const auto *group = dynamic_cast<const ExtrusionEntityCollection *>(&entity);
    return group != nullptr && group->no_sort && !group->entities.empty() && group->entities.front()->role() == erPerimeter;
}

}
