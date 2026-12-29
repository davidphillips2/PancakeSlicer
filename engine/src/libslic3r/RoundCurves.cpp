#include "RoundCurves.hpp"

#include "ClipperUtils.hpp"
#include "Point.hpp"
#include "Polygon.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace Slic3r {

static double turn_at(const Vec2d &a, const Vec2d &b, const Vec2d &c)
{
    const Vec2d in = b - a, out = c - b;
    return std::atan2(cross2(in, out), in.dot(out));
}

static std::vector<Vec2d> corners_of(const Polygon &polygon)
{
    std::vector<Vec2d> pts;
    for (const Point &p : polygon.points)
        pts.emplace_back(unscale(p));
    for (bool removed = true; removed && pts.size() > 3;) {
        removed = false;
        std::vector<Vec2d> kept;
        for (size_t i = 0; i < pts.size(); ++i) {
            const Vec2d &a = kept.empty() ? pts.back() : kept.back(), &b = pts[i], &c = i + 1 < pts.size() || kept.empty() ? pts[(i + 1) % pts.size()] : kept.front();
            const double side = std::min((b - a).norm(), (c - b).norm());
            if (side < 1e-6 || (std::abs(cross2(Vec2d(b - a), Vec2d(c - a))) < 0.003 * (c - a).norm() && (side < 0.02 || std::abs(turn_at(a, b, c)) < 0.005)))
                removed = true;
            else
                kept.emplace_back(b);
        }
        pts = std::move(kept);
    }
    return pts;
}

static bool round_coarse_curves(Polygon &polygon)
{
    constexpr double Widest = 29.5 * PI / 180., Coarse = 0.01, Chord = 0.002;
    std::vector<Vec2d> pts = corners_of(polygon);
    const int n = int(pts.size());
    if (n < 4)
        return false;
    auto at = [n](int i) { return ((i % n) + n) % n; };
    std::vector<double> length(n), turn(n);
    for (int i = 0; i < n; ++i) {
        length[i] = (pts[at(i + 1)] - pts[i]).norm();
        turn[i]   = turn_at(pts[at(i - 1)], pts[i], pts[at(i + 1)]);
    }
    auto same_turn = [](double a, double b) { return a * b > 0. && std::abs(a - b) < 0.005 + 0.05 * std::abs(b); };
    auto same_step = [&](int i, int j) { return std::abs(length[i] - length[j]) < 0.005 + 0.02 * length[j]; };
    auto joined    = [&](int i, int first) {
        return std::abs(turn[i]) < Widest && same_step(i, at(i - 1)) && same_step(i, first) && same_turn(turn[i], turn[at(first + 1)]);
    };

    struct Arc { bool set = false; Vec2d center; };
    std::vector<Arc> arcs(n);
    int start = 0;
    for (int i = 0; i < n; ++i)
        if (!same_step(i, at(i - 1)) || !same_turn(turn[i], turn[at(i - 1)])) {
            start = i;
            break;
        }
    bool found = false;
    for (int k = 0; k < n;) {
        const int first = at(start + k);
        int       count = 1;
        while (k + count < n && joined(at(first + count), first))
            ++count;
        const double theta = turn[at(first + 1)];
        if (count < 3) {
            k += std::max(1, count - 1);
            continue;
        }
        k += count;
        double step = 0.;
        for (int i = 0; i < count; ++i)
            step += length[at(first + i)] / count;
        const double radius   = 0.5 * step / std::sin(0.5 * std::abs(theta));
        const double sagitta  = radius * (1. - std::cos(0.5 * theta));
        const int    middle   = at(first + count / 2);
        const Vec2d  a = pts[middle], b = pts[at(middle + 1)], along = (b - a).normalized();
        const Vec2d  center   = 0.5 * (a + b) + (theta > 0. ? 1. : -1.) * (radius - sagitta) * Vec2d(-along.y(), along.x());
        bool         on_circle = sagitta > Coarse;
        for (int i = 0; i <= count && on_circle; ++i)
            on_circle = std::abs((pts[at(first + i)] - center).norm() - radius) < 0.2 * sagitta;
        if (!on_circle)
            continue;
        found = true;
        for (int i = 0; i < count; ++i)
            arcs[at(first + i)] = { true, center };
        if (count >= n - 1)
            continue;
        auto finish = [&](int joint, int cut, int beyond, int edge) {
            if (arcs[edge].set || !same_turn(turn[joint], theta) || length[edge] >= step)
                return;
            const Vec2d  dir  = (pts[cut] - pts[beyond]).normalized(), from = pts[cut] - center;
            const double half = from.dot(dir), root = half * half - from.squaredNorm() + radius * radius;
            const double grow = std::copysign(std::sqrt(std::max(0., root)), half) - half;
            if (root < 0. || std::abs(grow) > std::min(3. * sagitta, 0.5 * (pts[cut] - pts[beyond]).norm()))
                return;
            pts[cut] += grow * dir;
            arcs[edge] = { true, center };
        };
        finish(first, at(first - 1), at(first - 2), at(first - 1));
        finish(at(first + count), at(first + count + 1), at(first + count + 2), at(first + count));
    }
    if (!found)
        return false;

    Points out;
    for (int i = 0; i < n; ++i) {
        out.emplace_back(scaled<coord_t>(pts[i]));
        if (!arcs[i].set)
            continue;
        const Vec2d  a = pts[i] - arcs[i].center, b = pts[at(i + 1)] - arcs[i].center;
        const double ra = a.norm(), rb = b.norm(), sweep = std::atan2(cross2(a, b), a.dot(b));
        const int    pieces = std::max(1, int(std::ceil(std::abs(sweep) / (2. * std::acos(1. - Chord / std::max(ra, Chord))))));
        for (int k = 1; k < pieces; ++k) {
            const double t = double(k) / pieces, angle = std::atan2(a.y(), a.x()) + t * sweep;
            out.emplace_back(scaled<coord_t>(Vec2d(arcs[i].center + (ra + t * (rb - ra)) * Vec2d(std::cos(angle), std::sin(angle)))));
        }
    }
    polygon.points = std::move(out);
    return true;
}

void round_coarse_curves(ExPolygons &slices)
{
    bool changed = false;
    for (ExPolygon &island : slices) {
        changed |= round_coarse_curves(island.contour);
        for (Polygon &hole : island.holes)
            changed |= round_coarse_curves(hole);
    }
    if (changed)
        slices = union_ex(slices);
}

} // namespace Slic3r
