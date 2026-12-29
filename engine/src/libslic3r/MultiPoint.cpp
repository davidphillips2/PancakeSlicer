#include "MultiPoint.hpp"
#include "SVG.hpp"
#include "BoundingBox.hpp"
#include "Point.hpp"
#include "libslic3r.h"
#include <cmath>
#include "Line.hpp"
#include <limits>
#include <cstddef>
#include <utility>
#include <cassert>
#include <vector>
#include <cstdlib>
#include <algorithm>
#include <array>
#include <optional>

#ifdef PANCAKE_X86_ASM
#include "asm/Dispatch.hpp"
#endif

namespace Slic3r {

void MultiPoint::scale(double factor)
{
    for (Point &pt : points)
        pt *= factor;
}

void MultiPoint::scale(double factor_x, double factor_y)
{
    for (Point &pt : points)
    {
		pt(0) = coord_t(pt(0) * factor_x);
		pt(1) = coord_t(pt(1) * factor_y);
    }
}

void MultiPoint::translate(const Point &v)
{
    for (Point &pt : points)
        pt += v;
}

void MultiPoint::rotate(double cos_angle, double sin_angle)
{
    for (Point &pt : this->points) {
        double cur_x = double(pt(0));
        double cur_y = double(pt(1));
        pt(0) = coord_t(round(cos_angle * cur_x - sin_angle * cur_y));
        pt(1) = coord_t(round(cos_angle * cur_y + sin_angle * cur_x));
    }
}

void MultiPoint::rotate(double angle, const Point &center)
{
    double s = sin(angle);
    double c = cos(angle);
    for (Point &pt : points) {
        Vec2crd v(pt - center);
        pt(0) = (coord_t)round(double(center(0)) + c * v[0] - s * v[1]);
        pt(1) = (coord_t)round(double(center(1)) + c * v[1] + s * v[0]);
    }
}

double MultiPoint::length() const
{
    const Lines& lines = this->lines();
    double len = 0;
    for (auto it = lines.cbegin(); it != lines.cend(); ++it) {
        len += it->length();
    }
    return len;
}

int MultiPoint::find_point(const Point &point) const
{
    for (const Point &pt : this->points)
        if (pt == point)
            return int(&pt - &this->points.front());
    return -1;
}

int MultiPoint::find_point(const Point &point, double scaled_epsilon) const
{
    if (scaled_epsilon == 0) return this->find_point(point);

    auto dist2_min = std::numeric_limits<double>::max();
    auto eps2      = scaled_epsilon * scaled_epsilon;
    int  idx_min   = -1;
    for (const Point &pt : this->points) {
        double d2 = (pt - point).cast<double>().squaredNorm();
        if (d2 < dist2_min) {
            idx_min   = int(&pt - &this->points.front());
            dist2_min = d2;
        }
    }
    return dist2_min < eps2 ? idx_min : -1;
}

bool MultiPoint::has_boundary_point(const Point &point) const
{
    double dist = (point.projection_onto(*this) - point).cast<double>().norm();
    return dist < SCALED_EPSILON;
}

BoundingBox MultiPoint::bounding_box() const
{
    return BoundingBox(this->points);
}

bool MultiPoint::has_duplicate_points() const
{
    for (size_t i = 1; i < points.size(); ++i)
        if (points[i-1] == points[i])
            return true;
    return false;
}

bool MultiPoint::remove_duplicate_points()
{
    size_t j = 0;
    for (size_t i = 1; i < points.size(); ++i) {
        if (points[j] == points[i]) {
        } else {
            ++ j;
            if (j < i)
                points[j] = points[i];
        }
    }
    if (++ j < points.size()) {
        points.erase(points.begin() + j, points.end());
        return true;
    }
    return false;
}

bool MultiPoint::intersection(const Line& line, Point* intersection) const
{
    Lines lines = this->lines();
    for (Lines::const_iterator it = lines.begin(); it != lines.end(); ++it) {
        if (it->intersection(line, intersection)) return true;
    }
    return false;
}

bool MultiPoint::first_intersection(const Line& line, Point* intersection) const
{
    bool   found = false;
    double dmin  = 0.;
    for (const Line &l : this->lines()) {
        Point ip;
        if (l.intersection(line, &ip)) {
            if (! found) {
                found = true;
                dmin = (line.a - ip).cast<double>().norm();
                *intersection = ip;
            } else {
                double d = (line.a - ip).cast<double>().norm();
                if (d < dmin) {
                    dmin = d;
                    *intersection = ip;
                }
            }
        }
    }
    return found;
}

bool MultiPoint::intersections(const Line &line, Points *intersections) const
{
    size_t intersections_size = intersections->size();
    for (const Line &polygon_line : this->lines()) {
        Point intersection;
        if (polygon_line.intersection(line, &intersection))
            intersections->emplace_back(std::move(intersection));
    }
    return intersections->size() > intersections_size;
}

namespace {

#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
struct FarthestPoint {
    double distance_sq;
    size_t index;
};
static_assert(sizeof(Point) == 16 && sizeof(coord_t) == 8);
static_assert(sizeof(Point3) == 24);
extern "C" FarthestPoint pancake_furthest(const Point *, size_t, size_t);
extern "C" FarthestPoint pancake_furthest3(const Point3 *, size_t, size_t);
const bool use_furthest = avx512_enabled("PANCAKE_DISABLE_DP_ASM");
constexpr size_t max_furthest_span = 512;
#endif

template<int Dim>
class PolylineBlocks
{
    static constexpr size_t block_size = 16;
    static constexpr double max_coord  = 1e12;
    using Vecd      = Vec<Dim, double>;
    using Coords    = std::array<std::vector<double>, Dim>;
    using Distances = Eigen::Array<double, int(block_size), 1>;

    struct Blocks {
        size_t              count = 0;
        Coords              low;
        Coords              high;
        Coords              center;
        std::vector<double> radius;
    };

public:
    template<class PointsType>
    PolylineBlocks(const PointsType &pts, const double tolerance) : m_tolerance(std::abs(tolerance))
    {
        if (pts.size() < 4 * block_size)
            return;
#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
        if (use_furthest && pts.size() <= max_furthest_span + 1)
            return;
#endif
        Index index;
        for (int axis = 0; axis < Dim; ++ axis) {
            index.coords[axis].resize(pts.size() - pts.size() % block_size);
            for (size_t i = 0; i < index.coords[axis].size(); ++ i)
                index.coords[axis][i] = double(pts[i][axis]);
        }
        index.blocks = group(index.coords, index.coords);
        for (int axis = 0; axis < Dim; ++ axis)
            for (size_t block = 0; block < index.blocks.count; ++ block)
                if (index.blocks.low[axis][block] < - max_coord || index.blocks.high[axis][block] > max_coord)
                    return;
        index.flat  = Dim == 2 || std::all_of(pts.begin(), pts.end(), [&pts](const auto &pt) { return pt[Dim - 1] == pts.front()[Dim - 1]; });
        index.large = group(index.blocks.low, index.blocks.high);
        m_index     = std::move(index);
    }

    template<class PointsType>
    std::pair<double, size_t> furthest(const PointsType &pts, const size_t anchor_idx, const size_t floater_idx) const
    {
#if defined(PANCAKE_X86_ASM) && !defined(__FMA__)
        if (use_furthest && floater_idx - anchor_idx >= 6 && floater_idx - anchor_idx <= max_furthest_span) {
            FarthestPoint hit;
            if constexpr (Dim == 2)
                hit = pancake_furthest(pts.data(), anchor_idx, floater_idx);
            else
                hit = pancake_furthest3(pts.data(), anchor_idx, floater_idx);
            return { hit.distance_sq, hit.index };
        }
#endif
        const auto  &a  = pts[anchor_idx];
        const auto  &b  = pts[floater_idx];
        const Vecd   v  = (b - a).template cast<double>();
        const double l2 = v.squaredNorm();
        auto distance_to_squared = [&a, &b, &v, l2](const auto &pt) {
            const Vecd va = (pt - a).template cast<double>();
            if (l2 == 0.0)
                return va.squaredNorm();
            const double t = va.dot(v) / l2;
            if (t <= 0.0)
                return va.squaredNorm();
            else if (t >= 1.0)
                return (pt - b).template cast<double>().squaredNorm();
            return (t * v - va).squaredNorm();
        };

        double max_dist_sq  = 0.0;
        size_t furthest_idx = anchor_idx;
        auto scan = [&](const size_t begin, const size_t end) {
            for (size_t i = begin; i < end; ++ i)
                if (const double dist_sq = distance_to_squared(pts[i]); dist_sq > max_dist_sq) {
                    max_dist_sq  = dist_sq;
                    furthest_idx = i;
                }
        };

        const size_t first       = anchor_idx + 1;
        const size_t first_block = (first + block_size - 1) / block_size;
        const size_t last_block  = m_index ? std::min(floater_idx / block_size, m_index->blocks.count) : 0;
        if (last_block < first_block + 2) {
            scan(first, floater_idx);
            return { max_dist_sq, furthest_idx };
        }
        const Coords &coords = m_index->coords;
        const Blocks &small            = m_index->blocks, &large = m_index->large;

        const Vecd   origin      = a.template cast<double>();
        const size_t first_large = (first_block + block_size - 1) / block_size;
        const size_t last_large  = std::max(first_large, std::min(last_block / block_size, large.count));
        const bool   use_large   = first_large < last_large;
        const double scale       = l2 > 0. ? 1. / l2 : 0.;
        auto measure = [&](const Coords &coords, const size_t begin) -> Distances {
            using Group = Eigen::Map<const Distances>;
            const Distances x = Group(coords[0].data() + begin) - origin.x();
            const Distances y = Group(coords[1].data() + begin) - origin.y();
            if (m_index->flat) {
                const Distances t = ((x * v.x() + y * v.y()) * scale).max(0.).min(1.);
                return (x - t * v.x()).square() + (y - t * v.y()).square();
            }
            const Distances z = Group(coords[Dim - 1].data() + begin) - origin[Dim - 1];
            const Distances t = ((x * v.x() + y * v.y() + z * v[Dim - 1]) * scale).max(0.).min(1.);
            return (x - t * v.x()).square() + (y - t * v.y()).square() + (z - t * v[Dim - 1]).square();
        };
        auto furthest_center = [&](const Blocks &blocks, const size_t begin, const size_t end) {
            double distance = -1.;
            size_t out      = begin;
            for (size_t block = begin; block < end; block += block_size) {
                const size_t    count     = std::min(block_size, end - block);
                const Distances distances = measure(blocks.center, block);
                for (size_t i = 0; i < count; ++ i)
                    if (distances[i] > distance) {
                        distance = distances[i];
                        out      = block + i;
                    }
            }
            return out;
        };

        size_t far_block;
        if (use_large) {
            const size_t far_large = furthest_center(large, first_large, last_large);
            far_block = furthest_center(small, far_large * block_size, (far_large + 1) * block_size);
        } else
            far_block = furthest_center(small, first_block, last_block);
        double reached = 0.;
        for (size_t i = far_block * block_size; i < (far_block + 1) * block_size; ++ i)
            reached = std::max(reached, distance_to_squared(pts[i]));
        const double needed        = std::max(std::sqrt(reached), m_tolerance) * (1. - 1e-9);
        const double needed_points = needed > 2. ? (needed - 2.) * (needed - 2.) : 0.;

        auto visit = [&](const Blocks &blocks, const size_t begin, const size_t end, const auto &visit_block) {
            for (size_t block = begin; block < end; block += block_size) {
                const size_t    count     = std::min(block_size, end - block);
                const Distances distances = measure(blocks.center, block);
                for (size_t i = 0; i < count; ++ i)
                    if (const double slack = needed - blocks.radius[block + i]; slack <= 0. || distances[i] >= slack * slack)
                        visit_block(block + i);
            }
        };
        auto visit_points = [&](const size_t block) {
            const Distances distances = measure(coords, block * block_size);
            if (distances.maxCoeff() < needed_points)
                return;
            for (size_t i = 0; i < block_size; ++ i)
                if (distances[i] >= needed_points)
                    scan(block * block_size + i, block * block_size + i + 1);
        };

        scan(first, first_block * block_size);
        if (use_large) {
            visit(small, first_block, first_large * block_size, visit_points);
            visit(large, first_large, last_large, [&](const size_t large) {
                visit(small, large * block_size, (large + 1) * block_size, visit_points);
            });
            visit(small, last_large * block_size, last_block, visit_points);
        } else
            visit(small, first_block, last_block, visit_points);
        scan(last_block * block_size, floater_idx);
        return { max_dist_sq, furthest_idx };
    }

private:
    static Blocks group(const Coords &lows, const Coords &highs)
    {
        Blocks out;
        out.count = lows[0].size() / block_size;
        out.radius.assign(out.count, 0.);
        for (int axis = 0; axis < Dim; ++ axis) {
            out.low[axis].resize(out.count);
            out.high[axis].resize(out.count);
            out.center[axis].resize(out.count + block_size);
            for (size_t block = 0; block < out.count; ++ block) {
                const double *begin_low = lows[axis].data() + block * block_size, *begin_high = highs[axis].data() + block * block_size;
                double low = begin_low[0], high = begin_high[0];
                for (size_t i = 1; i < block_size; ++ i) {
                    low  = std::min(low,  begin_low[i]);
                    high = std::max(high, begin_high[i]);
                }
                out.low[axis][block]    = low;
                out.high[axis][block]   = high;
                out.center[axis][block] = 0.5 * (low + high);
                out.radius[block]      += 0.25 * (high - low) * (high - low);
            }
        }
        for (double &radius : out.radius)
            radius = std::sqrt(radius) * (1. + 1e-9) + 2.;
        return out;
    }

    struct Index {
        bool   flat = true;
        Coords coords;
        Blocks blocks;
        Blocks large;
    };

    double               m_tolerance;
    std::optional<Index> m_index;
};

template<int Dim, class PointsType>
PointsType douglas_peucker(const PointsType &pts, const double tolerance)
{
    thread_local PointsType          result_pts;
    thread_local std::vector<size_t> dpStack;
    const double tolerance_sq = tolerance * tolerance;
    result_pts.clear();
    dpStack.clear();
    if (! pts.empty()) {
        size_t anchor_idx  = 0;
        size_t floater_idx = pts.size() - 1;
        result_pts.emplace_back(pts.front());
        if (anchor_idx != floater_idx) {
            const PolylineBlocks<Dim> blocks(pts, tolerance);
            dpStack.emplace_back(floater_idx);
            for (;;) {
                const auto [max_dist_sq, furthest_idx] = blocks.furthest(pts, anchor_idx, floater_idx);
                if (max_dist_sq <= tolerance_sq) {
                    result_pts.emplace_back(pts[floater_idx]);
                    anchor_idx = floater_idx;
                    assert(dpStack.back() == floater_idx);
                    dpStack.pop_back();
                    if (dpStack.empty())
                        break;
                    floater_idx = dpStack.back();
                } else {
                    floater_idx = furthest_idx;
                    dpStack.emplace_back(floater_idx);
                }
            }
        }
        assert(result_pts.front() == pts.front());
        assert(result_pts.back()  == pts.back());
    }
    return result_pts;
}

}

Points MultiPoint::_douglas_peucker(const Points &pts, const double tolerance)
{
    return douglas_peucker<2>(pts, tolerance);
}

struct vis_node{
    vis_node(const size_t& idx, const size_t& _prev_idx, const size_t& _next_idx, const double& _area) : pt_idx(idx), prev_idx(_prev_idx), next_idx(_next_idx), area(_area) {}
    size_t pt_idx, prev_idx, next_idx;
    double area;
    bool operator<(const vis_node& other) { return (this->area < other.area); }
};
Points MultiPoint::visivalingam(const Points& pts, const double tolerance)
{
    assert(pts.size() >= 2);
    Points results;
    auto effective_area = [pts](const size_t& curr_pt_idx, const size_t& prev_pt_idx, const size_t& next_pt_idx)->coordf_t {
        const Point& curr = pts[curr_pt_idx];
        const Point& prev = pts[prev_pt_idx];
        const Point& next = pts[next_pt_idx];
		const Vec2d curr_to_next = (next - curr).cast<double>();
		const Vec2d prev_to_next = (prev - curr).cast<double>();
		return 0.50 * abs(cross2(curr_to_next, prev_to_next));
    };
    std::vector<coordf_t> areas;
    areas.reserve(pts.size());
    std::vector<vis_node*> node_list;
    node_list.resize(pts.size());
    std::vector<vis_node*> heap;
    heap.reserve(pts.size());
    for (size_t i = 1; i < pts.size() - 1; ++ i) {
        coordf_t area = effective_area(i, i - 1, i + 1);
        node_list[i] = new vis_node(i, i - 1, i + 1, area);
        heap.push_back(node_list[i]);
    }
    std::make_heap(heap.begin(), heap.end());
    double min_area = -std::numeric_limits<double>::max();
    while (!heap.empty()) {
        vis_node* curr = heap.front();
        std::pop_heap(heap.begin(), heap.end());
        heap.pop_back();
        assert(curr == node_list[curr->pt_idx]);
        min_area = std::max(min_area, curr->area);
        vis_node* prev = node_list[curr->prev_idx];
        if(prev != nullptr){
            prev->next_idx = curr->next_idx;
            prev->area = effective_area(prev->pt_idx, prev->prev_idx, prev->next_idx);
            std::make_heap(heap.begin(), heap.end());
        }
        vis_node* next = node_list[curr->next_idx];
        if(next != nullptr){
            next->prev_idx = curr->prev_idx;
            next->area = effective_area(next->pt_idx, next->prev_idx, next->next_idx);
            std::make_heap(heap.begin(), heap.end());
        }
         areas[curr->pt_idx] = min_area;
        node_list[curr->pt_idx] = nullptr;
        delete curr;
    }
    node_list.clear();
    node_list.shrink_to_fit();
    auto use_point = [areas, tolerance](const size_t& idx)->bool {
        assert(idx < areas.size());
        if(idx == 0 || idx == areas.size() - 1){
            return true;
        }
        else{
            return areas[idx] > tolerance;
        }
    };
    for (size_t i = 0; i < pts.size(); ++i) {
        if (use_point(i)){
            results.push_back(pts[i]);
        }
    }
    assert(results.size() >= 2);
    return results;
}

Points MultiPoint::concave_hull_2d(const Points& pts, const double tolerence)
{
    Points hull;
    int n = (int)pts.size();
    if (n >= 3) {
        int k = 0;
        hull.resize(n);
        for (int i = 0; i < n; ++i) {
            while (k >= 2 && pts[i].ccw(hull[k - 2], hull[k - 1]) <= 0 && -pts[i].ccw(hull[k - 2], hull[k - 1]) / (pts[i] - hull[k - 1]).norm() < tolerence)
                --k;
            hull[k++] = pts[i];
        }
        hull.resize(k);
        if (hull.front() == hull.back())
            hull.pop_back();
    }
    return hull;
}


 double MultiPoint::squaredDistanceToLineSegment(const Point& p, const Point& v, const Point& w) {
    double l2 = (v - w).squaredNorm();
    if (l2 == 0.0) return (p - v).squaredNorm();
    double t = std::max(0.0, std::min(1.0, ((p - v).dot(w - v)) / l2));
    Point projection{v.x() + t * (w.x() - v.x()), v.y() + t * (w.y() - v.y())};
    return (p - projection).squaredNorm();
}

 double MultiPoint::minimumDistanceBetweenLinesDefinedByPoints(const Points& A, const Points& B) {
    double min_distance = std::numeric_limits<double>::infinity();

    for (size_t i = 0; i < A.size() - 1; ++i) {
        for (const auto& b : B) {
            double distance = squaredDistanceToLineSegment(b, A[i], A[i + 1]);
            min_distance = std::min(min_distance, std::sqrt(distance));
        }
    }

    for (size_t i = 0; i < B.size() - 1; ++i) {
        for (const auto& a : A) {
            double distance = squaredDistanceToLineSegment(a, B[i], B[i + 1]);
            min_distance = std::min(min_distance, std::sqrt(distance));
        }
    }

    return min_distance;
}

void MultiPoint3::translate(const Point3& v)
{
    for (Point3& pt : points)
        pt += v;
}

double MultiPoint3::length() const
{
    const Lines3& lines = this->lines();
    double        len   = 0;
    for (auto it = lines.cbegin(); it != lines.cend(); ++it) {
        len += it->length();
    }
    return len;
}

BoundingBox3 MultiPoint3::bounding_box() const { return BoundingBox3(this->points); }

bool MultiPoint3::remove_duplicate_points()
{
    size_t j = 0;
    for (size_t i = 1; i < points.size(); ++i) {
        if (points[j] == points[i]) {
        } else {
            ++ j;
            if (j < i)
                points[j] = points[i];
        }
    }

    if (++j < points.size())
    {
        points.erase(points.begin() + j, points.end());
        return true;
    }

    return false;
}

Points3 MultiPoint3::_douglas_peucker(const Points3& pts, double tolerance)
{
    return douglas_peucker<3>(pts, tolerance);
}

BoundingBox get_extents(const MultiPoint &mp)
{ 
    return BoundingBox(mp.points);
}

BoundingBox get_extents_rotated(const Points &points, double angle)
{ 
    BoundingBox bbox;
    if (! points.empty()) {
        double s = sin(angle);
        double c = cos(angle);
        Points::const_iterator it = points.begin();
        double cur_x = (double)(*it)(0);
        double cur_y = (double)(*it)(1);
        bbox.min(0) = bbox.max(0) = (coord_t)round(c * cur_x - s * cur_y);
        bbox.min(1) = bbox.max(1) = (coord_t)round(c * cur_y + s * cur_x);
        for (++it; it != points.end(); ++it) {
            double cur_x = (double)(*it)(0);
            double cur_y = (double)(*it)(1);
            coord_t x = (coord_t)round(c * cur_x - s * cur_y);
            coord_t y = (coord_t)round(c * cur_y + s * cur_x);
            bbox.min(0) = std::min(x, bbox.min(0));
            bbox.min(1) = std::min(y, bbox.min(1));
            bbox.max(0) = std::max(x, bbox.max(0));
            bbox.max(1) = std::max(y, bbox.max(1));
        }
        bbox.defined = true;
    }
    return bbox;
}

BoundingBox get_extents_rotated(const MultiPoint &mp, double angle)
{
    return get_extents_rotated(mp.points, angle);
}

void MultiPoint::symmetric_y(const coord_t &x_axis)
{
    for (Point &pt : points) {
        pt(0) = 2 * x_axis - pt(0);
    }
}

void MultiPoint3::rotate(double cos_angle, double sin_angle)
{
    for (Point3 &pt : this->points) {
        double cur_x = double(pt(0));
        double cur_y = double(pt(1));
        pt(0) = coord_t(round(cos_angle * cur_x - sin_angle * cur_y));
        pt(1) = coord_t(round(cos_angle * cur_y + sin_angle * cur_x));
    }
}

void MultiPoint3::rotate(double angle, const Point3 &center)
{
    double s = sin(angle);
    double c = cos(angle);
    for (Point3 &pt : points) {
        Vec3crd v(pt - center);
        pt(0) = (coord_t)round(double(center(0)) + c * v[0] - s * v[1]);
        pt(1) = (coord_t)round(double(center(1)) + c * v[1] + s * v[0]);
    }
}

int MultiPoint3::find_point(const Point &point) const
{
    for (const Point3 &pt : this->points)
        if (pt.to_point() == point)
            return int(&pt - &this->points.front());
    return -1;
}

int MultiPoint3::find_point(const Point &point, double scaled_epsilon) const
{
    if (scaled_epsilon == 0) return this->find_point(point);

    auto dist2_min = std::numeric_limits<double>::max();
    auto eps2      = scaled_epsilon * scaled_epsilon;
    int  idx_min   = -1;
    for (const Point3 &pt : this->points) {
        double d2 = (pt.to_point() - point).cast<double>().squaredNorm();
        if (d2 < dist2_min) {
            idx_min   = int(&pt - &this->points.front());
            dist2_min = d2;
        }
    }
    return (dist2_min < eps2) ? idx_min : -1;
}

int MultiPoint3::find_point(const Point3 &point) const
{
    for (const Point3 &pt : this->points)
        if (pt == point)
            return int(&pt - &this->points.front());
    return -1;
}

int MultiPoint3::find_point(const Point3 &point, double scaled_epsilon) const
{
    if (scaled_epsilon == 0) return this->find_point(point);

    auto dist2_min = std::numeric_limits<double>::max();
    auto eps2      = scaled_epsilon * scaled_epsilon;
    int  idx_min   = -1;
    for (const Point3 &pt : this->points) {
        double d2 = (pt - point).cast<double>().squaredNorm();
        if (d2 < dist2_min) {
            idx_min   = int(&pt - &this->points.front());
            dist2_min = d2;
        }
    }
    return (dist2_min < eps2) ? idx_min : -1;
}

}
