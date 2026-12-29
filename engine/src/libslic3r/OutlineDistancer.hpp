#ifndef slic3r_OutlineDistancer_hpp_
#define slic3r_OutlineDistancer_hpp_

#include "AABBTreeLines.hpp"
#include "FloatLanes.hpp"
#include "Line.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace Slic3r {

template<typename LineType> class OutlineDistancer
{
public:
    using Line     = LineType;
    using Lines    = AABBTreeLines::LinesDistancer<LineType>;
    using Scalar   = typename Lines::Scalar;
    using Floating = typename Lines::Floating;
    using Position = Vec<LineType::Dim, Scalar>;

    static constexpr size_t no_hint = size_t(-1);

    OutlineDistancer() = default;
    explicit OutlineDistancer(std::vector<LineType> &&lines) : m_lines(std::move(lines))
    {
        if (m_lines.get_tree().empty())
            return;
        m_segments.reserve(m_lines.get_lines().size());
        m_nodes.reserve(m_lines.get_lines().size() / 2 + 1);
        build(0);
    }

    template<bool SIGNED_DISTANCE> double distance(const Position &point, size_t &hint) const
    {
        if (m_nodes.empty())
            return std::numeric_limits<double>::infinity();
        double     best = hint < m_segments.size() ? line_alg::distance_to_squared(m_segments[hint], point) : std::numeric_limits<double>::infinity();
        float      limit = float(best) * slack;
        const FloatLanes low_x = FloatLanes::Constant(float_below(point.x())), high_x = FloatLanes::Constant(float_above(point.x()));
        const FloatLanes low_y = FloatLanes::Constant(float_below(point.y())), high_y = FloatLanes::Constant(float_above(point.y()));
        struct Entry { float squared; int child; };
        Entry stack[max_stack];
        int   top = 0;
        stack[top++] = {0.f, 0};
        while (top > 0) {
            const Entry entry = stack[--top];
            if (entry.squared > limit)
                continue;
            if (entry.child < 0) {
                if (const double squared = line_alg::distance_to_squared(m_segments[~entry.child], point); squared < best) {
                    best  = squared;
                    limit = float(best) * slack;
                    hint  = size_t(~entry.child);
                }
                continue;
            }
            const Node &node = m_nodes[entry.child];
            const FloatLanes  x = (node.min[0] - high_x).max(low_x - node.max[0]).max(FloatLanes::Zero());
            const FloatLanes  y = (node.min[1] - high_y).max(low_y - node.max[1]).max(FloatLanes::Zero());
            const FloatLanes  squared = x * x + y * y;
            const int   first = top;
            for (unsigned open = lanes_at_most(squared, FloatLanes::Constant(limit)).bits() & ((1u << node.count) - 1u); open != 0; open &= open - 1) {
                const int   i   = lowest_lane(open);
                const float gap = squared[i];
                int         at  = top++;
                for (; at > first && stack[at - 1].squared < gap; --at)
                    stack[at] = stack[at - 1];
                stack[at] = {gap, node.child[i]};
            }
        }
        const double distance = std::sqrt(best);
        return SIGNED_DISTANCE ? distance * outside(point) : distance;
    }

    bool clear_along(const Vec2d &from, const Vec2d &to, double radius) const
    {
        if (m_nodes.empty())
            return true;
        constexpr double padding = 0.002;
        const double     reach   = radius + padding;
        const Vec2d      step    = to - from;
        const double     length  = step.norm();
        const Vec2d      normal  = length > 0. ? Vec2d(-step.y() / length, step.x() / length) : Vec2d(1., 0.);
        const FloatLanes low_x   = FloatLanes::Constant(float_below(std::min(from.x(), to.x()) - reach));
        const FloatLanes high_x  = FloatLanes::Constant(float_above(std::max(from.x(), to.x()) + reach));
        const FloatLanes low_y   = FloatLanes::Constant(float_below(std::min(from.y(), to.y()) - reach));
        const FloatLanes high_y  = FloatLanes::Constant(float_above(std::max(from.y(), to.y()) + reach));
        const FloatLanes from_x  = FloatLanes::Constant(float(from.x())), from_y = FloatLanes::Constant(float(from.y()));
        const FloatLanes twice_reach = FloatLanes::Constant(float(2. * reach));
        const float      nx = float(normal.x()), ny = float(normal.y());
        int              stack[max_stack];
        int              top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node      &node  = m_nodes[stack[--top]];
            const FloatLanes ax    = node.min[0] - from_x, bx = node.max[0] - from_x, ay = node.min[1] - from_y, by = node.max[1] - from_y;
            const FloatLanes side  = ((ax + bx) * nx + (ay + by) * ny).abs() - ((bx - ax) * std::abs(nx) + (by - ay) * std::abs(ny));
            const LaneMask   near_ = lanes_at_most(node.min[0], high_x) & lanes_at_most(low_x, node.max[0]) & lanes_at_most(node.min[1], high_y) &
                                   lanes_at_most(low_y, node.max[1]) & lanes_at_most(side, twice_reach);
            for (unsigned open = near_.bits() & ((1u << node.count) - 1u); open != 0; open &= open - 1) {
                const int child = node.child[lowest_lane(open)];
                if (child >= 0)
                    stack[top++] = child;
                else if (!clear_of(m_segments[~child], from, to, radius))
                    return false;
            }
        }
        return true;
    }

    template<bool sorted> auto intersections_with_line(const LineType &line) const { return m_lines.template intersections_with_line<sorted>(line); }

private:
    struct Node
    {
        FloatLanes min[2], max[2];
        int  child[4];
        int  count{0};
    };

    static bool clear_of(const LineType &line, const Vec2d &from, const Vec2d &to, double radius)
    {
        const Vec2d a = line.a.template head<2>().template cast<double>(), b = line.b.template head<2>().template cast<double>();
        const auto  turn = [](const Vec2d &o, const Vec2d &p, const Vec2d &q) { return (p.x() - o.x()) * (q.y() - o.y()) - (p.y() - o.y()) * (q.x() - o.x()); };
        const auto  gap  = [](const Vec2d &p, const Vec2d &q, const Vec2d &point) {
            const Vec2d  v  = q - p, w = point - p;
            const double l2 = v.squaredNorm();
            const double t  = l2 > 0. ? std::clamp(w.dot(v) / l2, 0., 1.) : 0.;
            return (t * v - w).squaredNorm();
        };
        const double limit = radius * radius;
        if (gap(from, to, a) <= limit || gap(from, to, b) <= limit || gap(a, b, from) <= limit || gap(a, b, to) <= limit)
            return false;
        const double a_side = turn(from, to, a), b_side = turn(from, to, b), from_side = turn(a, b, from), to_side = turn(a, b, to);
        return (a_side > 0. && b_side > 0.) || (a_side < 0. && b_side < 0.) || (from_side > 0. && to_side > 0.) || (from_side < 0. && to_side < 0.);
    }

    static constexpr float slack     = 1.000001f;
    static constexpr int   max_stack = 128;

    int outside(const Position &point) const
    {
        const auto side = [](const std::pair<int, int> &hits) {
            if (hits.first < 0)
                return 0;
            const bool above = hits.first % 2 == 1, below = hits.second % 2 == 1;
            return above != below ? 2 : above ? -1 : 1;
        };
        if (const int along_x = side(ray_hits<0>(point)); along_x != 2)
            return along_x;
        const int along_y = side(ray_hits<1>(point));
        return along_y == 2 ? 0 : along_y;
    }

    template<int axis> std::pair<int, int> ray_hits(const Position &point) const
    {
        constexpr int other = 1 - axis;
        const FloatLanes    low = FloatLanes::Constant(float_below(point[other])), high = FloatLanes::Constant(float_above(point[other]));
        int           above = 0, below = 0;
        int           stack[max_stack];
        int           top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node &node = m_nodes[stack[--top]];
            const LaneMask crossed = lanes_at_most(node.min[other], high) & lanes_at_most(low, node.max[other]);
            for (unsigned open = crossed.bits() & ((1u << node.count) - 1u); open != 0; open &= open - 1) {
                const int i = lowest_lane(open);
                if (node.child[i] >= 0) {
                    stack[top++] = node.child[i];
                    continue;
                }
                const LineType &line = m_segments[~node.child[i]];
                if (point[other] < std::min(line.a[other], line.b[other]) || point[other] >= std::max(line.a[other], line.b[other]))
                    continue;
                if (point[axis] > std::max(line.a[axis], line.b[axis]))
                    ++above;
                else if (point[axis] < std::min(line.a[axis], line.b[axis]))
                    ++below;
                else {
                    const Floating t   = (point[other] - line.a[other]) / Floating(line.b[other] - line.a[other]);
                    const Floating hit = line.a[axis] + t * (line.b[axis] - line.a[axis]);
                    if (point[axis] > hit)
                        ++above;
                    else if (point[axis] < hit)
                        ++below;
                    else
                        return {-1, -1};
                }
            }
        }
        return {above, below};
    }

    int build(size_t source)
    {
        const auto &tree  = m_lines.get_tree();
        const int   index = int(m_nodes.size());
        m_nodes.emplace_back();
        size_t slots[4];
        int    count = 0;
        if (tree.node(source).is_leaf())
            slots[count++] = source;
        else
            for (const size_t child : {source * 2 + 1, source * 2 + 2})
                if (tree.node(child).is_leaf())
                    slots[count++] = child;
                else {
                    slots[count++] = child * 2 + 1;
                    slots[count++] = child * 2 + 2;
                }
        for (int axis = 0; axis < 2; ++axis) {
            m_nodes[index].min[axis].setConstant(std::numeric_limits<float>::infinity());
            m_nodes[index].max[axis].setConstant(-std::numeric_limits<float>::infinity());
            for (int i = 0; i < count; ++i) {
                m_nodes[index].min[axis][i] = float_below(tree.node(slots[i]).bbox.min()[axis]);
                m_nodes[index].max[axis][i] = float_above(tree.node(slots[i]).bbox.max()[axis]);
            }
        }
        m_nodes[index].count = count;
        for (int i = 0; i < count; ++i) {
            int child;
            if (const auto &node = tree.node(slots[i]); node.is_leaf()) {
                child = ~int(m_segments.size());
                m_segments.push_back(m_lines.get_line(node.idx));
            } else
                child = build(slots[i]);
            m_nodes[index].child[i] = child;
        }
        return index;
    }

    Lines                 m_lines;
    std::vector<Node>     m_nodes;
    std::vector<LineType> m_segments;
};

}

#endif
