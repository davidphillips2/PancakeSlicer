//Copyright (c) 2021 Ultimaker B.V.
//CuraEngine is released under the terms of the AGPLv3 or higher.

#include "DistanceField.hpp"
#include "../FillRectilinear.hpp"
#include "../../ClipperUtils.hpp"
#include "libslic3r/libslic3r.h"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Line.hpp"

#include <cstdint>
#include <cstddef>
#include <limits>
#include <algorithm>
#include <cmath>
#include <cassert>
#include <cstdlib>
#include <tbb/parallel_for.h>
#include <utility>

#ifdef LIGHTNING_DISTANCE_FIELD_DEBUG_OUTPUT
#include "../../SVG.hpp"
#endif

namespace Slic3r::FillLightning
{

constexpr coord_t radius_per_cell_size = 6;

#ifdef LIGHTNING_DISTANCE_FIELD_DEBUG_OUTPUT
void export_distance_field_to_svg(const std::string &path, const Polygons &outline, const Polygons &overhang, const std::list<DistanceField::UnsupportedCell> &unsupported_points, const Points &points = {})
{
    coordf_t    stroke_width = scaled<coordf_t>(0.01);
    BoundingBox bbox         = get_extents(outline);

    bbox.offset(SCALED_EPSILON);
    SVG svg(path, bbox);
    svg.draw_outline(outline, "green", stroke_width);
    svg.draw_outline(overhang, "blue", stroke_width);

    for (const DistanceField::UnsupportedCell &cell : unsupported_points)
        svg.draw(cell.loc, "cyan", coord_t(stroke_width));

    for (const Point &pt : points)
        svg.draw(pt, "red", coord_t(stroke_width));
}
#endif

OutlineBlocks::OutlineBlocks(const Polygons &outlines) : m_empty(outlines.empty())
{
    for (const Polygon &contour : outlines)
        this->add(contour);
    this->finish();
}

void OutlineBlocks::add(const Polygon &contour)
{
    if (contour.size() <= 2)
        return;
    m_lines.reserve(m_lines.size() + contour.size());
    Point prev = contour.points.back();
    for (const Point &p2 : contour.points) {
        m_lines.emplace_back(prev, p2);
        prev = p2;
    }
}

void OutlineBlocks::finish()
{
    for (size_t begin = 0; begin < m_lines.size(); begin += block_size) {
        BoundingBox bbox;
        for (size_t i = begin; i < std::min(begin + block_size, m_lines.size()); ++i) {
            bbox.merge(m_lines[i].a);
            bbox.merge(m_lines[i].b);
        }
        m_min_x.emplace_back(double(bbox.min.x()));
        m_max_x.emplace_back(double(bbox.max.x()));
        m_min_y.emplace_back(double(bbox.min.y()));
        m_max_y.emplace_back(double(bbox.max.y()));
    }
}

bool OutlineBlocks::contains_or_touches(const Point &point) const
{
    const double x = double(point.x()), y = double(point.y());
    bool         inside = false;
    for (size_t block = 0; block < m_min_x.size(); ++block) {
        if (m_min_y[block] > y || m_max_y[block] < y || m_max_x[block] < x)
            continue;
        for (size_t i = block * block_size; i < std::min((block + 1) * block_size, m_lines.size()); ++i) {
            const Point &a       = m_lines[i].a;
            const Point &b       = m_lines[i].b;
            const bool   a_below = a.y() < point.y();
            const bool   b_below = b.y() < point.y();
            if (b.y() == point.y() && (b.x() == point.x() || (a.y() == point.y() && (b.x() > point.x()) == (a.x() < point.x()))))
                return true;
            if (a_below == b_below || (a.x() < point.x() && b.x() <= point.x()))
                continue;
            if (a.x() >= point.x() && b.x() > point.x())
                inside = !inside;
            else {
                const int64_t d = int64_t(a.x() - point.x()) * int64_t(b.y() - point.y()) - int64_t(b.x() - point.x()) * int64_t(a.y() - point.y());
                if (d == 0)
                    return true;
                if ((d > 0) == (b.y() > a.y()))
                    inside = !inside;
            }
        }
    }
    return inside;
}

double OutlineBlocks::nearest(const Point &point, Point &nearest_point, std::vector<double> &distances) const
{
    double d2 = std::numeric_limits<double>::max();
    if (m_lines.empty())
        return d2;

    const size_t count = m_min_x.size();
    distances.resize(count);
    {
        const double  x = double(point.x()), y = double(point.y());
        const double *min_x = m_min_x.data(), *max_x = m_max_x.data(), *min_y = m_min_y.data(), *max_y = m_max_y.data();
        double       *out = distances.data();
        for (size_t block = 0; block < count; ++block) {
            const double left = min_x[block] - x, right = x - max_x[block], below = min_y[block] - y, above = y - max_y[block];
            double       dx = left > right ? left : right, dy = below > above ? below : above;
            dx         = dx > 0. ? dx : 0.;
            dy         = dy > 0. ? dy : 0.;
            out[block] = dx * dx + dy * dy;
        }
    }

    double limit = std::numeric_limits<double>::max();
    auto   scan  = [this, &point, &nearest_point, &d2, &limit](const size_t block) {
        bool closer = false;
        for (size_t i = block * block_size; i < std::min((block + 1) * block_size, m_lines.size()); ++i) {
            const Point  &a     = m_lines[i].a;
            const Point  &b     = m_lines[i].b;
            const coord_t min_x = std::min(a.x(), b.x());
            const coord_t max_x = std::max(a.x(), b.x());
            const coord_t min_y = std::min(a.y(), b.y());
            const coord_t max_y = std::max(a.y(), b.y());
            const double  dx    = point.x() < min_x ? double(min_x - point.x()) :
                                  (point.x() > max_x ? double(point.x() - max_x) : 0.);
            const double  dy    = point.y() < min_y ? double(min_y - point.y()) :
                                  (point.y() > max_y ? double(point.y() - max_y) : 0.);
            if (dx * dx + dy * dy < d2) {
                Point closest_point;
                if (const double d = line_alg::distance_to_squared(m_lines[i], point, &closest_point); d < d2) {
                    d2            = d;
                    nearest_point = closest_point;
                    closer        = true;
                }
            }
        }
        if (closer)
            limit = std::min(limit, Slic3r::sqr(std::sqrt(d2) * (1. + 1e-9) + 2.));
    };

    scan(std::min_element(distances.begin(), distances.end()) - distances.begin());
    d2 = std::numeric_limits<double>::max();
    for (size_t block = 0; block < count; ++block)
        if (distances[block] <= limit)
            scan(block);
    return d2;
}

DistanceField::DistanceField(const coord_t& radius, const Polygons& current_outline, const BoundingBox& current_outlines_bbox, const Polygons& current_overhang) :
    m_cell_size(radius / radius_per_cell_size),
    m_supporting_radius(radius),
    m_unsupported_points_bbox(current_outlines_bbox)
{
    m_supporting_radius2 = Slic3r::sqr(int64_t(radius));
    const BoundingBox overhang_bbox = get_extents(current_overhang);
    ExPolygons expolys = offset2_ex(union_ex(current_overhang), -m_cell_size / 2, m_cell_size / 2);
    for (const ExPolygon &expoly : expolys) {
        const Points sampled_points               = sample_grid_pattern(expoly, m_cell_size, overhang_bbox);
        const size_t unsupported_points_prev_size = m_unsupported_points.size();
        m_unsupported_points.resize(unsupported_points_prev_size + sampled_points.size());

        OutlineBlocks outline;
        outline.add(expoly.contour);
        for (const Polygon &hole : expoly.holes)
            outline.add(hole);
        outline.finish();

        tbb::parallel_for(tbb::blocked_range<size_t>(0, sampled_points.size()), [&self = *this, &outline = std::as_const(outline), &sampled_points = std::as_const(sampled_points), &unsupported_points_prev_size = std::as_const(unsupported_points_prev_size)](const tbb::blocked_range<size_t> &range) -> void {
            std::vector<double> distances;
            for (size_t sp_idx = range.begin(); sp_idx < range.end(); ++sp_idx) {
                const Point &sp = sampled_points[sp_idx];
                Point        nearest_point;
                const double d2 = outline.nearest(sp, nearest_point, distances);
                self.m_unsupported_points[unsupported_points_prev_size + sp_idx] = {sp, coord_t(std::sqrt(d2))};
            }
        });
    }
    for (const UnsupportedCell &cell : m_unsupported_points)
        m_unsupported_points_bbox.merge(cell.loc);
    std::stable_sort(m_unsupported_points.begin(), m_unsupported_points.end(), [&radius](const UnsupportedCell &a, const UnsupportedCell &b) {
        constexpr coord_t prime_for_hash = 191;
        return std::abs(b.dist_to_boundary - a.dist_to_boundary) > radius ?
               a.dist_to_boundary < b.dist_to_boundary :
               (PointHash{}(a.loc) % prime_for_hash) < (PointHash{}(b.loc) % prime_for_hash);
        });

    m_unsupported_points_erased.resize(m_unsupported_points.size());
    std::fill(m_unsupported_points_erased.begin(), m_unsupported_points_erased.end(), false);

    m_unsupported_points_grid.initialize(m_unsupported_points, [&self = std::as_const(*this)](const Point &p) -> Point { return self.to_grid_point(p); });

    assert(m_unsupported_points.size() == m_unsupported_points_grid.size());

#ifdef LIGHTNING_DISTANCE_FIELD_DEBUG_OUTPUT
    {
        static int iRun = 0;
        export_distance_field_to_svg(debug_out_path("FillLightning-DistanceField-%d.svg", iRun++), current_outline, current_overhang, m_unsupported_points);
    }
#endif
}

void DistanceField::update(const Point& to_node, const Point& added_leaf)
{
    Vec2d       v  = (added_leaf - to_node).cast<double>();
    auto        l2 = v.squaredNorm();
    Vec2d       extent = Vec2d(-v.y(), v.x()) * m_supporting_radius / sqrt(l2);

    BoundingBox grid;
    {
        Point diagonal(m_supporting_radius, m_supporting_radius);
        grid = BoundingBox(added_leaf - diagonal, added_leaf + diagonal);

        grid.min.x() = std::max(grid.min.x(), m_unsupported_points_bbox.min.x());
        grid.min.y() = std::max(grid.min.y(), m_unsupported_points_bbox.min.y());
        grid.max.x() = std::min(grid.max.x(), m_unsupported_points_bbox.max.x());
        grid.max.y() = std::min(grid.max.y(), m_unsupported_points_bbox.max.y());

        grid.min = this->to_grid_point(grid.min);
        grid.max = this->to_grid_point(grid.max);
    }

    Point grid_addr;
    Point grid_loc;
    for (grid_addr.y() = grid.min.y(); grid_addr.y() <= grid.max.y(); ++grid_addr.y()) {
        for (grid_addr.x() = grid.min.x(); grid_addr.x() <= grid.max.x(); ++grid_addr.x()) {
            grid_loc = this->from_grid_point(grid_addr);
            if ((grid_loc - added_leaf).cast<int64_t>().squaredNorm() > m_supporting_radius2) {
                Vec2d  vx = (grid_loc - to_node).cast<double>();
                double d  = v.dot(vx);
                if (d >= 0 && d <= l2) {
                    d = extent.dot(vx);
                    if (d < -1. || d > 1.)
                        continue;
                }
            }
            if (const size_t cell_idx = m_unsupported_points_grid.find_cell_idx(grid_addr); cell_idx != std::numeric_limits<size_t>::max()) {
                const UnsupportedCell &cell = m_unsupported_points[cell_idx];
                if ((cell.loc - added_leaf).cast<int64_t>().squaredNorm() <= m_supporting_radius2) {
                    m_unsupported_points_erased[cell_idx] = true;
                    m_unsupported_points_grid.mark_erased(grid_addr);
                }
            }
        }
    }
}

#if 0
void DistanceField::update(const Point &to_node, const Point &added_leaf)
{
    const Point supporting_radius_point(m_supporting_radius, m_supporting_radius);
    const BoundingBox grid(this->to_grid_point(added_leaf - supporting_radius_point), this->to_grid_point(added_leaf + supporting_radius_point));

    for (coord_t grid_y = grid.min.y(); grid_y <= grid.max.y(); ++grid_y) {
        for (coord_t grid_x = grid.min.x(); grid_x <= grid.max.x(); ++grid_x) {
            if (auto it = m_unsupported_points_grid.find({grid_x, grid_y}); it != m_unsupported_points_grid.end()) {
                std::list<UnsupportedCell>::iterator &list_it = it->second;
                UnsupportedCell                      &cell    = *list_it;
                if ((cell.loc - added_leaf).cast<int64_t>().squaredNorm() <= m_supporting_radius2) {
                    m_unsupported_points.erase(list_it);
                    m_unsupported_points_grid.erase(it);
                }
            }
        }
    }
}
#endif

}
