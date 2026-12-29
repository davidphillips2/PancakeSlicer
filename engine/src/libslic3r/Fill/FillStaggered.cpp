#include "FillStaggered.hpp"

#include "../AABBTreeLines.hpp"
#include "../ClipperUtils.hpp"
#include "../ExtrusionEntity.hpp"
#include "../ExtrusionEntityCollection.hpp"
#include "../Layer.hpp"
#include "../PrintConfig.hpp"
#include "../Surface.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace Slic3r {

namespace {

constexpr int    Directions = 3;
constexpr double SampleStep = 1.;
constexpr double RampSlope  = 0.015;

struct Area
{
    AABBTreeLines::LinesDistancer<Line> tree;

    explicit Area(const ExPolygons &polygons) : tree(to_lines(polygons)) {}
    double distance(const Point &p) const { return std::max(0., unscale<double>(tree.distance_from_lines<true>(p))); }
};

const Layer *step(const Layer *layer, int count)
{
    for (; layer != nullptr && count != 0; count += count > 0 ? -1 : 1)
        layer = count > 0 ? layer->upper_layer : layer->lower_layer;
    return layer;
}

ExPolygons sparse_areas(const Layer *layer, int thickness)
{
    ExPolygons out;
    if (layer != nullptr)
        for (const LayerRegion *region : layer->regions())
            for (const Surface &surface : region->fill_surfaces.surfaces)
                if (surface.surface_type == stInternal && surface.thickness_layers == thickness)
                    out.emplace_back(surface.expolygon);
    return out;
}

ExPolygons not_shared(const Layer *layer, const Layer *other, int thickness, double tolerance)
{
    const ExPolygons here = sparse_areas(layer, thickness), there = sparse_areas(other, thickness);
    return here.empty() || there.empty() ? here : diff_ex(here, offset_ex(there, float(scale_(tolerance))));
}

}

class StaggeredHeights
{
public:
    StaggeredHeights(const Layer &layer, const PrintRegionConfig &config, std::optional<double> top, int thickness, double height, double line_width, int families) : m_height(height)
    {
        if (!top)
            return;
        const double highest = double(families - 1) / families;
        const bool   bricks  = !config.is_infill_first.value && config.brick_walls.value == BrickWalls::HalfLayer && 1.75 * height < line_width;
        m_lowest             = bricks ? 0.5 : 0.;
        m_step               = bricks ? 0.5 / (families - 1) : (config.nonplanar_sublayer_walls.value ? std::min(0.5, highest) : highest) / (families - 1);
        m_drop               = config.is_infill_first.value ? m_step * (families - 1) : 0.;
        const double ceiling = *top;
        m_own.set(&layer, thickness, line_width, ceiling, bricks, m_drop > 0.);
        m_below.set(step(&layer, -thickness), thickness, line_width, ceiling, bricks, m_drop > 0.);
        m_reach = 0.5 * m_step * (families - 1) * std::max(m_own.room, m_below.room) / RampSlope;
        if (const ExPolygons floor = not_shared(&layer, step(&layer, -thickness), thickness, line_width); !floor.empty())
            m_floor.emplace(floor);
    }

    bool   even() const { return !m_own.solid && !m_below.solid && !m_floor; }
    double raise(int family, const Point &p) const { return this->share(family) * this->room(m_own, p); }
    double thick(int family, const Point &p) const
    {
        return m_height + this->raise(family, p) - (m_floor && m_floor->distance(p) <= 0. ? 0. : this->share(family) * this->room(m_below, p));
    }

private:
    struct Level
    {
        double              open = 0., room = 0.;
        std::optional<Area> solid;

        void set(const Layer *layer, int thickness, double line_width, double ceiling, bool steady, bool sunk)
        {
            if (layer == nullptr || layer->lower_layer == nullptr || layer->print_z > ceiling)
                return;
            const Layer *below = step(layer, -thickness), *above = step(layer, thickness);
            open               = layer->lower_layer->lower_layer == nullptr || (above != nullptr && above->print_z > ceiling) ? 0.5 : 1.;
            room               = layer->upper_layer != nullptr && !sunk ? layer->upper_layer->height : layer->height;
            if (steady)
                return;
            ExPolygons near_solid = not_shared(layer, below, thickness, line_width);
            append(near_solid, not_shared(layer, above, thickness, line_width));
            if (!near_solid.empty())
                solid.emplace(union_ex(near_solid));
        }
    };

    double room(const Level &level, const Point &p) const
    {
        return level.room * (level.solid ? std::min(level.open, 0.5 + 0.5 * std::min(1., level.solid->distance(p) / m_reach)) : level.open);
    }
    double share(int family) const { return family == 0 ? -m_drop : m_lowest > 0. ? m_lowest + m_step * (family - 1) : m_step * family - m_drop; }

    double              m_height, m_lowest = 0., m_step = 0., m_drop = 0., m_reach = 1.;
    Level               m_own, m_below;
    std::optional<Area> m_floor;
};

namespace {

struct Join
{
    size_t edge;
    double from, to;
    int    family;
};

class Joins
{
public:
    Joins(const ExPolygons &boundary) : m_tree(to_lines(boundary)), m_edges(m_tree.get_lines().size()) {}

    void add(const Point &a, const Point &b, int family)
    {
        if (const Join join = this->place(a, b, family); join.from < join.to)
            m_edges[join.edge].emplace_back(join);
    }

    template<class Fn> void split(const Point &a, const Point &b, int family, Fn &&fn) const
    {
        const Join          own = this->place(a, b, family);
        std::vector<double> cuts{ 0., 1. };
        const Line         &line    = m_tree.get_line(own.edge);
        const double        length  = line.length();
        const double        from    = this->along(line, a), to = this->along(line, b);
        auto                portion = [from, to](double t) { return std::clamp((t - from) / (to - from), 0., 1.); };
        if (own.from >= own.to || length <= 0.) {
            fn(a, b, 1);
            return;
        }
        for (const Join &other : m_edges[own.edge])
            if (other.family != family)
                cuts.insert(cuts.end(), { portion(other.from), portion(other.to) });
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end(), [&](double x, double y) { return (y - x) * std::abs(to - from) < scale_(0.05); }), cuts.end());
        if (cuts.size() < 2)
            cuts.push_back(1.);
        cuts.back() = 1.;
        for (size_t i = 1; i < cuts.size(); ++i) {
            const double  mid = from + (to - from) * 0.5 * (cuts[i - 1] + cuts[i]);
            std::set<int> stacked{ family };
            for (const Join &other : m_edges[own.edge])
                if (mid > other.from && mid < other.to)
                    stacked.insert(other.family);
            fn(lerp(a, b, cuts[i - 1]), lerp(a, b, cuts[i]), int(stacked.size()));
        }
    }

private:
    static double along(const Line &line, const Point &p)
    {
        const Vec2d v = (line.b - line.a).cast<double>();
        return (p - line.a).cast<double>().dot(v) / std::max(1., v.norm());
    }

    Join place(const Point &a, const Point &b, int family) const
    {
        const size_t edge = std::get<1>(m_tree.distance_from_lines_extra<false>(lerp(a, b, 0.5)));
        const double s = this->along(m_tree.get_line(edge), a), t = this->along(m_tree.get_line(edge), b);
        return { edge, std::min(s, t), std::max(s, t), family };
    }

    AABBTreeLines::LinesDistancer<Line> m_tree;
    std::vector<std::vector<Join>>      m_edges;
};

class Road
{
public:
    Road(const ExtrusionPath &model, const StaggeredHeights &heights, int family) : m_model(model), m_heights(heights), m_family(family) {}

    void add(const Point &a, const Point &b, int stacked)
    {
        const double length = (b - a).cast<double>().norm();
        const int    n      = m_heights.even() ? 1 : std::max(1, int(std::ceil(length / scale_(SampleStep))));
        for (int i = 0; i < n; ++i)
            this->lay(lerp(a, b, double(i) / n), lerp(a, b, double(i + 1) / n), stacked);
    }

    ExtrusionMultiPath *take() { return new ExtrusionMultiPath(m_paths); }
    bool                empty() const { return m_paths.empty(); }

private:
    void lay(const Point &a, const Point &b, int stacked)
    {
        const double za = m_heights.raise(m_family, a), zb = m_heights.raise(m_family, b);
        const double height = 0.5 * (m_heights.thick(m_family, a) + m_heights.thick(m_family, b)) / stacked;
        const Point3 end(b.x(), b.y(), scaled<coord_t>(zb));
        if (m_paths.empty() || std::abs(m_paths.back().height - height) > 5e-3) {
            ExtrusionPath path(Polyline3(Points3{ Point3(a.x(), a.y(), scaled<coord_t>(za)) }), m_model);
            path.mm3_per_mm   = m_model.mm3_per_mm * height / m_model.height;
            path.height       = float(height);
            path.width        = float(path.mm3_per_mm / height + height * (1. - 0.25 * PI));
            path.contour_base = 1.f;
            path.infill_rank = m_family + 1;
            m_paths.emplace_back(std::move(path));
        }
        Points3 &points = m_paths.back().polyline.points;
        if (points.size() > 1) {
            const Vec3d u = (points.back() - points[points.size() - 2]).cast<double>(), v = (end - points.back()).cast<double>();
            if (u.cross(v).norm() < 1e-4 * u.norm() * v.norm() && u.dot(v) > 0.)
                points.pop_back();
        }
        points.emplace_back(end);
        m_paths.back().z_contoured |= za != 0. || zb != 0.;
    }

    const ExtrusionPath    &m_model;
    const StaggeredHeights &m_heights;
    int                     m_family;
    ExtrusionPaths          m_paths;
};

}

void FillStaggered::fill_surface_extrusion(const Surface *surface, const FillParams &params, ExtrusionEntitiesPtr &out)
{
    if (this->layer == nullptr) {
        Fill::fill_surface_extrusion(surface, params, out);
        return;
    }
    const int   strands  = std::max(1, params.multiline);
    const int   families = Directions * std::min(2, strands);
    const float turn     = float(M_PI / Directions);
    const float angle    = this->_infill_direction(surface).first;

    const ExPolygons region = offset_ex(surface->expolygon, float(scale_(this->overlap - 0.5 * this->spacing)));
    if (region.empty())
        return;

    FillParams one = params;
    one.density    = params.density / float(Directions * strands);
    one.multiline  = 1;
    std::vector<Polylines> lines(families);
    for (int strand = 0; strand < strands; ++strand)
        for (int direction = 0; direction < Directions; ++direction)
            this->fill_surface_by_multilines(surface, one, { { direction * turn, float((strand - 0.5 * (strands - 1)) * this->spacing) } },
                                             lines[direction + Directions * (strand % 2)]);

    auto is_join = [angle, turn](int family, const Point &a, const Point &b) {
        const double direction = angle + family % Directions * turn + 0.5 * M_PI;
        const Vec2d  v         = (b - a).cast<double>();
        return std::abs(std::cos(direction) * v.y() - std::sin(direction) * v.x()) > 0.01 * v.norm();
    };
    Joins joins(region);
    for (int family = 0; family < families; ++family)
        for (const Polyline &line : lines[family])
            for (size_t i = 1; i < line.points.size(); ++i)
                if (is_join(family, line.points[i - 1], line.points[i]))
                    joins.add(line.points[i - 1], line.points[i], family);

    const ExtrusionPath model(params.extrusion_role, params.flow.mm3_per_mm(), params.flow.width(), params.flow.height());
    if (!m_heights)
        m_heights = std::make_shared<const StaggeredHeights>(*this->layer, *params.config, this->ceiling, surface->thickness_layers, params.flow.height(), this->spacing, families);
    for (int family = 0; family < families; ++family) {
        if (lines[family].empty())
            continue;
        auto *group = new ExtrusionEntityCollection();
        for (const Polyline &line : lines[family]) {
            Road road(model, *m_heights, family);
            for (size_t i = 1; i < line.points.size(); ++i)
                if (is_join(family, line.points[i - 1], line.points[i]))
                    joins.split(line.points[i - 1], line.points[i], family, [&road](const Point &a, const Point &b, int stacked) { road.add(a, b, stacked); });
                else
                    road.add(line.points[i - 1], line.points[i], 1);
            if (!road.empty())
                group->entities.emplace_back(road.take());
        }
        out.emplace_back(group);
    }
}

}
