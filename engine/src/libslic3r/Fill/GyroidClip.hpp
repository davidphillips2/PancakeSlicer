#pragma once

#include "AsmFill.hpp"
#include "../ExPolygon.hpp"
#include "../Polyline.hpp"
#include <clipper2/clipper.core.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace Slic3r::AsmFill {

struct WaveRow {
    std::vector<coord_t> along;
    std::vector<double>  phase;
};

class GyroidClip {
    struct Edge {
        Point a, b;
        bool reverse;
    };

    struct Cut {
        size_t segment;
        Point point;
        size_t edge;
    };

    struct Fragment {
        Point key;
        size_t edge;
        Polyline line;
    };

    static constexpr size_t no_edge = size_t(-1);
    static constexpr coord_t limit = 1000000000;
    const int axis;
    std::vector<Edge> edges;
    std::vector<coord_t> low, high, across;
    std::vector<size_t> active;
    std::vector<Cut> cuts;
    std::vector<Fragment> fragments;

    static bool in_range(coord_t v) { return v >= -limit && v <= limit; }

    bool add_ring(const Points &ring)
    {
        if (ring.size() < 3)
            return false;
        const Point *prev = &ring[ring.size() - 2], *a = &ring.back();
        for (const Point &b : ring) {
            if (!in_range(b.x()) || !in_range(b.y()) || *a == b)
                return false;
            edges.push_back({*a, b, prev->y() > a->y()});
            low.push_back(std::min((*a)[1 - axis], b[1 - axis]));
            high.push_back(std::max((*a)[1 - axis], b[1 - axis]));
            prev = a;
            a = &b;
        }
        return true;
    }

    static coord_t side(const Point &a, const Point &b, const Point &p)
    {
        return (p.x() - a.x()) * (b.y() - a.y()) - (p.y() - a.y()) * (b.x() - a.x());
    }

    static Point intersect(Point a, Point b, Point c, Point d)
    {
        if (a.y() < b.y())
            std::swap(a, b);
        if (c.y() < d.y())
            std::swap(c, d);
        if (a.y() == b.y()) {
            std::swap(a, c);
            std::swap(b, d);
        }
        if (c.y() == d.y()) {
            double slope = double(b.x() - a.x()) / double(b.y() - a.y());
            return Point(a.x() + Clipper2Lib::RoundNearest(slope * (c.y() - a.y())), c.y());
        }
        if ((b.x() - a.x()) * (d.y() - c.y()) > (d.x() - c.x()) * (b.y() - a.y())) {
            std::swap(a, c);
            std::swap(b, d);
        }
        Clipper2Lib::Point64 hit;
        Clipper2Lib::GetLineIntersectPt<coord_t>({a.x(), a.y()}, {b.x(), b.y()}, {c.x(), c.y()}, {d.x(), d.y()}, hit);
        return Point(hit.x, hit.y);
    }

    bool cut(const coord_t *x, const coord_t *y, size_t segment, size_t id)
    {
        const Edge &edge = edges[id];
        const Point a(x[segment], y[segment]), b(x[segment + 1], y[segment + 1]);
        const coord_t s = side(edge.a, edge.b, a), t = side(edge.a, edge.b, b);
        if (s && t && (s < 0) == (t < 0))
            return true;
        const coord_t u = side(a, b, edge.a), v = side(a, b, edge.b);
        if (u && v && (u < 0) == (v < 0))
            return true;
        if (std::min(std::abs(s), std::abs(t)) <= std::abs(edge.b.y() - edge.a.y()) ||
            std::min(std::abs(u), std::abs(v)) <= std::abs(b.y() - a.y()))
            return false;
        const Point hit = intersect(a, b, edge.a, edge.b);
        if (hit[axis] <= a[axis] || hit[axis] >= b[axis])
            return false;
        cuts.push_back({segment, hit, id});
        return true;
    }

    bool emit(const coord_t *x, const coord_t *y)
    {
        if (cuts.size() % 2)
            return false;
        std::sort(cuts.begin(), cuts.end(), [this](const Cut &a, const Cut &b) { return a.point[axis] < b.point[axis]; });
        for (size_t i = 0; i < cuts.size(); i += 2) {
            const Cut &a = cuts[i], &b = cuts[i + 1];
            if (a.point[axis] == b.point[axis] || (i && a.point[axis] == cuts[i - 1].point[axis]))
                return false;
            Points points;
            points.reserve(b.segment - a.segment + 2);
            points.push_back(a.point);
            for (size_t j = a.segment + 1; j <= b.segment; ++j)
                points.emplace_back(x[j], y[j]);
            points.push_back(b.point);
            size_t peak = points.size() - 1;
            while (peak > 0 && points[peak - 1].y() >= points[peak].y())
                --peak;
            size_t id = peak == 0 ? a.edge : peak + 1 == points.size() ? b.edge : no_edge;
            Point key = points[peak];
            if (id != no_edge && edges[id].reverse && edges[id].a.y() == edges[id].b.y())
                key.x() = -key.x();
            fragments.push_back({key, id, Polyline(std::move(points))});
        }
        return true;
    }

public:
    explicit GyroidClip(bool vertical) : axis(vertical ? 1 : 0) {}

    bool prepare(const ExPolygon &poly)
    {
        size_t count = poly.contour.points.size();
        for (const Polygon &hole : poly.holes)
            count += hole.points.size();
        size_t padded = (count + 7) & ~size_t(7);
        edges.reserve(count);
        low.reserve(padded);
        high.reserve(padded);
        active.resize(padded);
        if (!add_ring(poly.contour.points))
            return false;
        for (const Polygon &hole : poly.holes)
            if (!add_ring(hole.points))
                return false;
        low.resize(padded, limit + 1);
        high.resize(padded, -limit - 1);
        return true;
    }

    bool add(const WaveRow &row, coord_t origin, double offset, double scale, coord_t min, coord_t max)
    {
        const auto &along = row.along;
        if (!in_range(along.front()) || !in_range(along.back()) || !in_range(min) || !in_range(max))
            return false;
        const size_t count = asmfill_intervals(low.data(), high.data(), low.size(), min, max, active.data());
        if (count == 0)
            return true;
        across.resize(row.phase.size());
        asmfill_wave(row.phase.data(), across.data(), row.phase.size(), origin, offset, scale);
        const coord_t *x = axis ? across.data() : along.data();
        const coord_t *y = axis ? along.data() : across.data();
        cuts.clear();
        for (size_t k = 0; k < count; ++k) {
            const size_t id = active[k];
            const Edge &edge = edges[id];
            const auto [l, r] = std::minmax(edge.a[axis], edge.b[axis]);
            if (l <= along.front() || r >= along.back())
                return false;
            size_t i = std::lower_bound(along.begin(), along.end(), l) - along.begin() - 1;
            for (; i + 8 < along.size() && along[i + 7] <= r; i += 8) {
                unsigned hits = asmfill_crossings(x + i, y + i, edge.a.x(), edge.a.y(),
                                                  edge.b.x() - edge.a.x(), edge.b.y() - edge.a.y());
                for (; hits; hits &= hits - 1)
                    if (!cut(x, y, i + __builtin_ctz(hits), id))
                        return false;
            }
            for (; along[i] <= r; ++i)
                if (!cut(x, y, i, id))
                    return false;
        }
        return emit(x, y);
    }

    bool finish(Polylines &out)
    {
        std::sort(fragments.begin(), fragments.end(), [](const Fragment &a, const Fragment &b) {
            return a.key.y() == b.key.y() ? a.key.x() < b.key.x() : a.key.y() > b.key.y();
        });
        for (size_t i = 1; i < fragments.size(); ++i) {
            const Fragment &a = fragments[i - 1], &b = fragments[i];
            if (a.key.y() == b.key.y() && (a.edge != b.edge ||
                (a.edge != no_edge && edges[a.edge].a.y() != edges[a.edge].b.y())))
                return false;
        }
        out.reserve(fragments.size());
        for (Fragment &f : fragments)
            out.emplace_back(std::move(f.line));
        return true;
    }
};

}
