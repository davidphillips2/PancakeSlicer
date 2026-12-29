#include "ArrangeGrid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include <tbb/parallel_for.h>

#include "BoundingBox.hpp"
#include "ClipperUtils.hpp"
#include "Geometry/ConvexHull.hpp"
#include "Point.hpp"
#include "Polygon.hpp"
#include "Print.hpp"
#include "libslic3r.h"

namespace Slic3r { namespace arrangement {

namespace {

constexpr double EDGE_EPS = 1e-3;
constexpr size_t MOST_PLATES = 36;

struct Run { int y, x, len; };

struct Bitmap
{
    int w = 0, h = 0, stride = 0;
    std::vector<uint64_t> bits;

    Bitmap() = default;
    Bitmap(int w, int h) : w(w), h(h), stride((w + 63) / 64), bits(size_t(stride) * h) {}

    uint64_t       *row(int y) { return bits.data() + size_t(y) * stride; }
    const uint64_t *row(int y) const { return bits.data() + size_t(y) * stride; }

    template<class Op> void apply(int y, int x0, int x1, Op &&op)
    {
        x0 = std::max(x0, 0);
        x1 = std::min(x1, w - 1);
        if (y < 0 || y >= h || x0 > x1)
            return;
        uint64_t *r = row(y);
        const int w0 = x0 >> 6, w1 = x1 >> 6;
        for (int i = w0; i <= w1; ++i) {
            uint64_t mask = ~uint64_t(0);
            if (i == w0) mask &= ~uint64_t(0) << (x0 & 63);
            if (i == w1) mask &= ~uint64_t(0) >> (63 - (x1 & 63));
            op(r[i], mask);
        }
    }
    void fill(int y, int x0, int x1) { apply(y, x0, x1, [](uint64_t &word, uint64_t mask) { word |= mask; }); }
    void clear(int y, int x0, int x1) { apply(y, x0, x1, [](uint64_t &word, uint64_t mask) { word &= ~mask; }); }
};

int highest_bit(uint64_t v)
{
    int n = 0;
    for (int s = 32; s; s >>= 1)
        if (v >> s) { v >>= s; n += s; }
    return n;
}

int lowest_bit(uint64_t v) { return highest_bit(v & (~v + 1)); }

int next_set(const uint64_t *r, int stride, int from)
{
    from = std::max(from, 0);
    int i = from >> 6;
    if (i >= stride)
        return -1;
    uint64_t v = r[i] & (~uint64_t(0) << (from & 63));
    while (!v) {
        if (++i >= stride)
            return -1;
        v = r[i];
    }
    return i * 64 + lowest_bit(v);
}

int prev_set(const uint64_t *r, int stride, int from)
{
    if (from < 0)
        return -1;
    from = std::min(from, stride * 64 - 1);
    int i = from >> 6;
    uint64_t v = r[i] & (~uint64_t(0) >> (63 - (from & 63)));
    while (!v) {
        if (--i < 0)
            return -1;
        v = r[i];
    }
    return i * 64 + highest_bit(v);
}

std::vector<Run> to_runs(const Bitmap &m)
{
    std::vector<Run> runs;
    for (int y = 0; y < m.h; ++y) {
        const uint64_t *r = m.row(y);
        for (int x = next_set(r, m.stride, 0); x >= 0;) {
            int end = x;
            while (end < m.w && (r[end >> 6] >> (end & 63) & 1))
                ++end;
            runs.push_back({ y, x, end - x });
            x = end < m.w ? next_set(r, m.stride, end) : -1;
        }
    }
    return runs;
}

template<class Fn> void each_edge(const ExPolygons &polys, const Point &origin, double cell, Fn &&fn)
{
    auto ring = [&](const Points &pts) {
        for (size_t i = 0; i < pts.size(); ++i) {
            const Point &a = pts[i], &b = pts[i + 1 == pts.size() ? 0 : i + 1];
            fn(Vec2d(unscaled<double>(a.x() - origin.x()) / cell, unscaled<double>(a.y() - origin.y()) / cell),
               Vec2d(unscaled<double>(b.x() - origin.x()) / cell, unscaled<double>(b.y() - origin.y()) / cell));
        }
    };
    for (const ExPolygon &ex : polys) {
        ring(ex.contour.points);
        for (const Polygon &hole : ex.holes)
            ring(hole.points);
    }
}

template<class Fn> void each_touched(const Vec2d &a, const Vec2d &b, Fn &&fn)
{
    const Vec2d &lo = a.y() <= b.y() ? a : b, &hi = a.y() <= b.y() ? b : a;
    const int y0 = int(std::floor(lo.y() + EDGE_EPS)), y1 = std::max(y0, int(std::floor(hi.y() - EDGE_EPS)));
    const double dy = hi.y() - lo.y();
    for (int y = y0; y <= y1; ++y) {
        const double t0 = dy > 1e-9 ? std::clamp((y - lo.y()) / dy, 0., 1.) : 0., t1 = dy > 1e-9 ? std::clamp((y + 1 - lo.y()) / dy, 0., 1.) : 1.;
        const double xa = lo.x() + t0 * (hi.x() - lo.x()), xb = lo.x() + t1 * (hi.x() - lo.x());
        const int x0 = int(std::floor(std::min(xa, xb) + EDGE_EPS));
        fn(y, x0, std::max(x0, int(std::floor(std::max(xa, xb) - EDGE_EPS))));
    }
}

void fill_inside(Bitmap &m, const ExPolygons &polys, const Point &origin, double cell)
{
    std::vector<std::vector<double>> cross(m.h);
    each_edge(polys, origin, cell, [&](const Vec2d &a, const Vec2d &b) {
        const double lo = std::min(a.y(), b.y()), hi = std::max(a.y(), b.y());
        for (int y = std::max(0, int(std::ceil(lo - 0.5))); y < m.h && y + 0.5 < hi; ++y)
            cross[y].push_back(a.x() + (y + 0.5 - a.y()) / (b.y() - a.y()) * (b.x() - a.x()));
    });
    for (int y = 0; y < m.h; ++y) {
        std::sort(cross[y].begin(), cross[y].end());
        for (size_t k = 0; k + 1 < cross[y].size(); k += 2)
            m.fill(y, int(std::ceil(cross[y][k] - 0.5)), int(std::floor(cross[y][k + 1] - 0.5)));
    }
}

Bitmap cover(const ExPolygons &polys, const Point &origin, double cell, int w, int h)
{
    Bitmap m(w, h);
    fill_inside(m, polys, origin, cell);
    each_edge(polys, origin, cell, [&](const Vec2d &a, const Vec2d &b) { each_touched(a, b, [&](int y, int x0, int x1) { m.fill(y, x0, x1); }); });
    return m;
}

std::vector<Run> grow(const std::vector<Run> &runs, int w, int h, double radius, double cell, int &pad)
{
    pad = 0;
    if (radius <= 1e-6)
        return runs;
    std::vector<int> reach;
    for (int dy = 0;; ++dy) {
        const double y = std::max(0, dy - 1) * cell;
        if (y >= radius)
            break;
        reach.push_back(int(std::ceil(std::sqrt(radius * radius - y * y) / cell)));
    }
    pad = std::max(int(reach.size()) - 1, reach.front());
    Bitmap m(w + 2 * pad, h + 2 * pad);
    for (const Run &r : runs)
        for (int dy = 0; dy < int(reach.size()); ++dy)
            for (int y : { r.y - dy, r.y + dy })
                m.fill(y + pad, r.x + pad - reach[dy], r.x + pad + r.len - 1 + reach[dy]);
    return to_runs(m);
}

struct Obstacles
{
    Bitmap base;
    int    levels = 0;
    std::vector<uint64_t> table;
    std::vector<uint8_t>  used;

    Obstacles(int w, int h, int max_run) : base(w, h), used(h)
    {
        while ((2 << levels) <= max_run)
            ++levels;
        ++levels;
        table.assign(size_t(h) * levels * base.stride, 0);
    }

    uint64_t       *level(int y, int j) { return table.data() + (size_t(y) * levels + j) * base.stride; }
    const uint64_t *level(int y, int j) const { return table.data() + (size_t(y) * levels + j) * base.stride; }

    void stamp(const std::vector<Run> &runs, int x, int y)
    {
        for (const Run &r : runs)
            base.fill(y + r.y, x + r.x, x + r.x + r.len - 1);
        for (size_t i = 0; i < runs.size(); ++i) {
            const int row = y + runs[i].y;
            if ((i && runs[i - 1].y == runs[i].y) || row < 0 || row >= base.h)
                continue;
            used[row] = 1;
            std::copy_n(base.row(row), base.stride, level(row, 0));
            for (int j = 1; j < levels; ++j) {
                std::copy_n(level(row, j - 1), base.stride, level(row, j));
                or_shifted(level(row, j), base.stride, level(row, j - 1), base.stride, 1 << (j - 1));
            }
        }
    }

    static void or_shifted(uint64_t *dst, int n, const uint64_t *src, int stride, int shift)
    {
        const int words = shift >> 6, bits = shift & 63;
        n = std::min(n, stride - words);
        if (n <= 0)
            return;
        src += words;
        if (!bits) {
            for (int i = 0; i < n; ++i)
                dst[i] |= src[i];
            return;
        }
        const int inner = std::min(n, stride - words - 1);
        for (int i = 0; i < inner; ++i)
            dst[i] |= src[i] >> bits | src[i + 1] << (64 - bits);
        if (inner < n)
            dst[inner] |= src[inner] >> bits;
    }

    void block(uint64_t *dst, int n, const Run &r, int x, int y) const
    {
        const int row = y + r.y;
        if (row < 0 || row >= base.h || !used[row])
            return;
        const int j = highest_bit(uint64_t(r.len));
        or_shifted(dst, n, level(row, j), base.stride, x + r.x);
        if (r.len != 1 << j)
            or_shifted(dst, n, level(row, j), base.stride, x + r.x + r.len - (1 << j));
    }
};

struct Pose
{
    double angle = 0.;
    Point  min, max;
    int    w = 0, h = 0, pad = 0, stamp_pad = 0;
    std::vector<Run> test, stamp;
    Bitmap allowed;
};

struct Flat
{
    double angle = 0.;
    Point  min, max;
    Vec2d  size{ 0., 0. };
};

struct Shape
{
    std::vector<Pose> poses;
    std::vector<Flat> flats;
    double area = 0., hull = 0., box = 0., longest = 0.;
};

struct Spot
{
    int    plate = -1, pose = -1;
    double x = 0., y = 0., angle = 0.;
    Point  min, max;
};

struct Plate
{
    Obstacles items;
    int  x0 = std::numeric_limits<int>::max(), y0 = std::numeric_limits<int>::max(), x1 = std::numeric_limits<int>::min(), y1 = std::numeric_limits<int>::min();
    int  count = 0;
    std::vector<int> temp_types;
    std::set<int>    extruders;
    std::vector<uint8_t> full;
};

struct Solution
{
    std::vector<Spot>   spots;
    std::vector<size_t> order;
    int    unplaced = std::numeric_limits<int>::max(), plates = 0;
    size_t colours = 0;
    double box = 0.;
    int    mode = 0, start = 0;
    bool   rows = false;

    bool operator<(const Solution &o) const
    {
        return std::make_tuple(unplaced, plates, colours, box) < std::make_tuple(o.unplaced, o.plates, o.colours, o.box);
    }
};

enum Mode { Upward, Rightward, SmallBox, SquareBox, MODES };

ExPolygons shape_of(const ArrangePolygon &ap, bool hulls)
{
    if (!hulls && !ap.concave_polys.empty())
        return ap.concave_polys;
    if (ap.poly.contour.size() < 3)
        return {};
    ExPolygon ex(ap.poly.contour);
    ex.contour.make_counter_clockwise();
    return { ex };
}

double tightest_turn(const Points &hull)
{
    double best = std::numeric_limits<double>::max(), turn = 0.;
    const size_t step = hull.size() / 300 + 1;
    for (size_t i = 0; i < hull.size(); i += step) {
        const Vec2d along = (hull[(i + 1) % hull.size()] - hull[i]).cast<double>().normalized();
        Vec2d lo = Vec2d::Constant(std::numeric_limits<double>::max()), hi = -lo;
        for (const Point &p : hull) {
            const Vec2d q(along.dot(p.cast<double>()), along.x() * p.y() - along.y() * p.x());
            lo = lo.cwiseMin(q);
            hi = hi.cwiseMax(q);
        }
        if (const double area = (hi - lo).prod(); area < best) {
            best = area;
            turn = -std::atan2(along.y(), along.x());
        }
    }
    return turn;
}

std::pair<double, double> chord(const Polygon &convex, double y0, double y1)
{
    double lo = -std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::max();
    for (double y : { y0, y1 }) {
        double left = std::numeric_limits<double>::max(), right = -left;
        for (size_t i = 0; i < convex.size(); ++i) {
            const Vec2d a = unscaled(convex[i]), b = unscaled(convex[(i + 1) % convex.size()]);
            if (y < std::min(a.y(), b.y()) || y > std::max(a.y(), b.y()))
                continue;
            for (double x : { a.y() == b.y() ? a.x() : a.x() + (y - a.y()) / (b.y() - a.y()) * (b.x() - a.x()), a.y() == b.y() ? b.x() : a.x() + (y - a.y()) / (b.y() - a.y()) * (b.x() - a.x()) }) {
                left  = std::min(left, x);
                right = std::max(right, x);
            }
        }
        lo = std::max(lo, left);
        hi = std::min(hi, right);
    }
    return { lo, hi };
}

ExPolygons moved(ExPolygons polys, double angle, const Vec2crd &by)
{
    for (ExPolygon &ex : polys) {
        ex.rotate(angle);
        ex.translate(by.x(), by.y());
    }
    return polys;
}

}

bool grid_arrange(ArrangePolygons &items, const ArrangePolygons &fixed, const Polygon &bed, bool rect_bed, const ArrangeParams &params)
{
    const BoundingBox bb = bed.bounding_box();
    const Vec2d size(unscaled<double>(bb.size().x()), unscaled<double>(bb.size().y()));
    if (items.empty() || size.minCoeff() <= 0.)
        return items.empty();

    const double cell = std::max(0.5, std::sqrt(size.x() * size.y()) / 700.);
    const int W = std::max(1, int(std::floor(size.x() / cell + EDGE_EPS))), H = std::max(1, int(std::floor(size.y() / cell + EDGE_EPS)));
    const int stride = (W + 63) / 64;

    auto relief = [](const ArrangePolygon &ap) { return ap.nonplanar_relief > 0.; };
    const bool hulls = std::any_of(items.begin(), items.end(), relief) || std::any_of(fixed.begin(), fixed.end(), relief);

    auto gap_of = [&](const ArrangePolygon &ap) { return unscaled<double>(std::max(ap.inflation, params.min_obj_distance / 2)); };
    auto edge_of = [](const ArrangePolygon &ap) { const double keep = unscaled<double>(ap.inflation); return ap.brim_width > 0. ? std::min(keep, ap.brim_width) : keep; };
    double least = std::numeric_limits<double>::max(), most = 0.;
    for (const ArrangePolygon &ap : items) {
        least = std::min(least, gap_of(ap));
        most  = std::max(most, gap_of(ap));
    }
    for (const ArrangePolygons *list : { &fixed, &params.excluded_regions })
        for (const ArrangePolygon &ap : *list)
            least = std::min(least, unscaled<double>(ap.inflation));
    const int margin = int(std::ceil((most + least) / cell)) + 2;

    Bitmap inside(W, H);
    if (rect_bed)
        for (int y = 0; y < H; ++y)
            inside.fill(y, 0, W - 1);
    else {
        const ExPolygons outline = offset_ex(ExPolygon(bed), scaled<float>(0.02));
        fill_inside(inside, outline, bb.min, cell);
        each_edge(outline, bb.min, cell, [&](const Vec2d &a, const Vec2d &b) { each_touched(a, b, [&](int y, int x0, int x1) { inside.clear(y, x0, x1); }); });
    }
    Bitmap outside(W + 2, H + 2);
    for (int y = 0; y < H + 2; ++y) {
        outside.fill(y, 0, W + 1);
        if (y >= 1 && y <= H)
            for (int x = 0; x < W; ++x)
                if (inside.row(y - 1)[x >> 6] >> (x & 63) & 1)
                    outside.clear(y, x + 1, x + 1);
    }
    Obstacles walls(W + 2 * margin + 2, H + 2 * margin + 2, W + 2 * margin);
    walls.stamp(to_runs(outside), margin, margin);

    std::vector<Shape>  shapes;
    std::vector<size_t> shape_id(items.size());
    std::vector<size_t> source;
    for (size_t i = 0; i < items.size(); ++i) {
        const ArrangePolygon &a = items[i];
        size_t s = 0;
        for (; s < source.size(); ++s) {
            const ArrangePolygon &b = items[source[s]];
            if (a.inflation == b.inflation && a.brim_width == b.brim_width && a.rotation == b.rotation && a.poly.contour.points == b.poly.contour.points && a.concave_polys == b.concave_polys)
                break;
        }
        if (s == source.size())
            source.push_back(i);
        shape_id[i] = s;
    }
    shapes.resize(source.size());

    auto prepare = [&](size_t s) {
        const ArrangePolygon &ap = items[source[s]];
        Shape &shape = shapes[s];
        const ExPolygons polys = shape_of(ap, hulls);
        if (polys.empty())
            return;
        const Polygon hull = Geometry::convex_hull(to_points(polys));
        shape.area = area(polys) * SCALING_FACTOR * SCALING_FACTOR;
        shape.hull = hull.area() * SCALING_FACTOR * SCALING_FACTOR;
        std::vector<double> turns = { 0. };
        if (params.allow_rotations) {
            const double fit = tightest_turn(hull.points);
            turns = { 0., PI / 2, PI, 3 * PI / 2 };
            for (double extra : { fit, PI / 4 })
                if (const double r = std::fmod(std::fmod(extra, PI / 2) + PI / 2, PI / 2); r > 0.01 && r < PI / 2 - 0.01)
                    for (int k = 0; k < 4; ++k)
                        turns.push_back(r + k * PI / 2);
        }
        const double gap = gap_of(ap), edge = edge_of(ap);
        for (double turn : turns) {
            Pose pose;
            pose.angle = ap.rotation + turn;
            const ExPolygons turned = moved(polys, pose.angle, { 0, 0 });
            BoundingBox box = get_extents(turned);
            if (!hulls && ap.poly.contour.size() >= 3)
                box.merge(get_extents(moved({ ExPolygon(ap.poly.contour) }, pose.angle, { 0, 0 })));
            pose.min = box.min;
            pose.max = box.max;
            const Vec2d span(unscaled<double>(box.size().x()), unscaled<double>(box.size().y()));
            pose.w = std::max(1, int(std::ceil(span.x() / cell - EDGE_EPS)));
            pose.h = std::max(1, int(std::ceil(span.y() / cell - EDGE_EPS)));
            if (turn == 0. || turn == PI / 2)
                shape.flats.push_back({ pose.angle, pose.min, pose.max, span });
            shape.longest = std::max(shape.longest, span.maxCoeff());
            shape.box     = shape.box > 0. ? std::min(shape.box, span.x() * span.y()) : span.x() * span.y();
            if (pose.w > W || pose.h > H)
                continue;
            const std::vector<Run> solid = to_runs(cover(turned, pose.min, cell, pose.w, pose.h));
            pose.test  = grow(solid, pose.w, pose.h, gap - least, cell, pose.pad);
            pose.stamp = grow(solid, pose.w, pose.h, gap + least, cell, pose.stamp_pad);
            const bool twin = std::any_of(shape.poses.begin(), shape.poses.end(), [&](const Pose &p) {
                return p.w == pose.w && p.h == pose.h && std::equal(p.stamp.begin(), p.stamp.end(), pose.stamp.begin(), pose.stamp.end(),
                    [](const Run &a, const Run &b) { return a.y == b.y && a.x == b.x && a.len == b.len; });
            });
            if (twin)
                continue;
            bool some = false;
            for (double away : { edge, 0. }) {
                int pad;
                const std::vector<Run> wide = grow(solid, pose.w, pose.h, away, cell, pad);
                pose.allowed = Bitmap(stride * 64, H);
                for (int y = 0; y + pose.h <= H; ++y) {
                    uint64_t *row = pose.allowed.row(y);
                    for (const Run &r : wide)
                        walls.block(row, stride, r, margin + 1 - pad, margin + 1 + y - pad);
                    for (int k = 0; k < stride; ++k)
                        row[k] = ~row[k];
                    pose.allowed.clear(y, W - pose.w + 1, stride * 64 - 1);
                    some |= next_set(row, stride, 0) >= 0;
                }
                if (some)
                    break;
            }
            if (!some)
                continue;
            std::vector<Run> spread;
            spread.reserve(pose.test.size());
            for (size_t first : { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 })
                for (size_t k = first; k < pose.test.size(); k += 16)
                    spread.push_back(pose.test[k]);
            pose.test = std::move(spread);
            shape.poses.push_back(std::move(pose));
        }
    };
    if (params.parallel)
        tbb::parallel_for(size_t(0), shapes.size(), prepare);
    else
        for (size_t s = 0; s < shapes.size(); ++s)
            prepare(s);

    int longest_run = 1;
    for (const Shape &shape : shapes)
        for (const Pose &pose : shape.poses)
            for (const Run &r : pose.test)
                longest_run = std::max(longest_run, r.len);

    struct Fixture { std::vector<Run> runs; int x, y, w, h; bool loose; };
    auto fixture = [&](const ArrangePolygon &ap) {
        const ExPolygons polys = moved(shape_of(ap, hulls || ap.is_virt_object), ap.rotation, ap.translation);
        const BoundingBox box = get_extents(polys);
        Fixture f;
        f.loose = !ap.is_wipe_tower;
        f.x = int(std::floor(unscaled<double>(box.min.x() - bb.min.x()) / cell + EDGE_EPS));
        f.y = int(std::floor(unscaled<double>(box.min.y() - bb.min.y()) / cell + EDGE_EPS));
        f.w = std::max(1, int(std::ceil(unscaled<double>(box.max.x() - bb.min.x()) / cell - EDGE_EPS)) - f.x);
        f.h = std::max(1, int(std::ceil(unscaled<double>(box.max.y() - bb.min.y()) / cell - EDGE_EPS)) - f.y);
        const Point origin(bb.min.x() + scaled<coord_t>(f.x * cell), bb.min.y() + scaled<coord_t>(f.y * cell));
        int pad;
        f.runs = grow(to_runs(cover(polys, origin, cell, f.w, f.h)), f.w, f.h, unscaled<double>(ap.inflation) + least, cell, pad);
        for (Run &r : f.runs) {
            r.x -= pad;
            r.y -= pad;
        }
        return f;
    };
    std::vector<Fixture> regions;
    for (const ArrangePolygon &ap : params.excluded_regions)
        if (ap.poly.contour.size() >= 3)
            regions.push_back(fixture(ap));
    std::vector<std::vector<Fixture>> on_plate;
    for (const ArrangePolygon &ap : fixed)
        if (ap.bed_idx >= 0 && ap.poly.contour.size() >= 3) {
            on_plate.resize(std::max(on_plate.size(), size_t(ap.bed_idx) + 1));
            on_plate[ap.bed_idx].push_back(fixture(ap));
        }

    std::vector<int> kind(on_plate.size());
    auto alike = [](const std::vector<Fixture> &a, const std::vector<Fixture> &b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Fixture &f, const Fixture &g) {
            return f.x == g.x && f.y == g.y && f.loose == g.loose && std::equal(f.runs.begin(), f.runs.end(), g.runs.begin(), g.runs.end(),
                [](const Run &r, const Run &q) { return r.y == q.y && r.x == q.x && r.len == q.len; });
        });
    };
    for (size_t p = 0; p < on_plate.size(); ++p)
        kind[p] = on_plate[p].empty() ? 0 : p > 0 && alike(on_plate[p], on_plate[p - 1]) ? kind[p - 1] : int(p) + 1;

    const Vec2d anchor(params.align_center.x() * W, params.align_center.y() * H);
    auto stopped = [&] { return params.stopcondition && params.stopcondition(); };

    auto open_plate = [&](size_t index, bool bare = false) {
        Plate plate{ Obstacles(W + 2 * margin, H + 2 * margin, longest_run) };
        plate.full.assign(shapes.size(), 0);
        for (const Fixture &f : regions)
            plate.items.stamp(f.runs, margin + f.x, margin + f.y);
        if (index < on_plate.size())
            for (const Fixture &f : on_plate[index]) {
                if (bare && f.loose)
                    continue;
                plate.items.stamp(f.runs, margin + f.x, margin + f.y);
                plate.x0 = std::min(plate.x0, std::max(0, f.x));
                plate.y0 = std::min(plate.y0, std::max(0, f.y));
                plate.x1 = std::max(plate.x1, std::min(W, f.x + f.w));
                plate.y1 = std::max(plate.y1, std::min(H, f.y + f.h));
            }
        return plate;
    };

    auto find = [&](const Shape &shape, const Plate &plate, int mode, int start, Spot &spot) {
        const bool started = plate.x1 > plate.x0;
        double best = std::numeric_limits<double>::max();
        std::vector<std::pair<double, int>> rows;
        std::vector<uint64_t> free(stride);
        for (size_t v = 0; v < shape.poses.size(); ++v) {
            const Pose &pose = shape.poses[v];
            const int   last = W - pose.w;
            const Vec2d half(0.5 * pose.w, 0.5 * pose.h);
            const Vec2d aim = anchor - half - (started ? Vec2d(0., 0.) : Vec2d(start & 1 ? half.x() + least / cell : 0., start & 2 ? half.y() + least / cell : 0.));
            auto score = [&](double x, double y) {
                if (!started && !rect_bed)
                    return std::hypot(x - aim.x(), y - aim.y()) + 0.1 * std::max(pose.w, pose.h);
                const double bw = (started ? std::max<double>(plate.x1, x + pose.w) - std::min<double>(plate.x0, x) : pose.w);
                const double bh = (started ? std::max<double>(plate.y1, y + pose.h) - std::min<double>(plate.y0, y) : pose.h);
                const double near = rect_bed ? x + y : std::abs(x + 0.5 * pose.w - anchor.x()) + std::abs(y + 0.5 * pose.h - anchor.y());
                switch (mode) {
                case Upward: return (y + pose.h) * 4. + bh + (rect_bed ? x : near) * 0.01;
                case Rightward: return (x + pose.w) * 4. + bw + (rect_bed ? y : near) * 0.01;
                case SmallBox: return bw * bh + 0.35 * std::max(bw, bh) * std::max(bw, bh) + near;
                default: return 1000. * std::max(bw, bh) + bw * bh * 0.5 + near;
                }
            };
            const std::array<int, 5> stops = { 0, started ? std::clamp(plate.x0, 0, last) : 0, started ? std::clamp(plate.x1 - pose.w, 0, last) : last,
                                               std::clamp(int(std::floor(aim.x())), 0, last), last };
            rows.clear();
            for (int y = 0; y + pose.h <= H; ++y) {
                double bound = std::numeric_limits<double>::max();
                for (int x : stops)
                    bound = std::min(bound, score(x, y));
                if (bound < best)
                    rows.emplace_back(bound, y);
            }
            std::sort(rows.begin(), rows.end());
            for (const auto &[bound, y] : rows) {
                if (bound >= best)
                    break;
                std::fill(free.begin(), free.end(), 0);
                const uint64_t *allowed = pose.allowed.row(y);
                bool open = true;
                for (size_t k = 0; k < pose.test.size() && open; ++k) {
                    plate.items.block(free.data(), stride, pose.test[k], margin - pose.pad, margin + y - pose.pad);
                    if ((k & 7) == 7) {
                        open = false;
                        for (int i = 0; i < stride; ++i)
                            open |= (allowed[i] & ~free[i]) != 0;
                    }
                }
                for (int i = 0; i < stride; ++i)
                    free[i] = allowed[i] & ~free[i];
                for (int stop : stops)
                    for (int x : { next_set(free.data(), stride, stop), prev_set(free.data(), stride, stop) })
                        if (x >= 0)
                            if (const double s = score(x, y); s < best) {
                                best = s;
                                spot.pose = int(v);
                                spot.x    = x;
                                spot.y    = y;
                                spot.angle = pose.angle;
                                spot.min  = pose.min;
                                spot.max  = pose.max;
                            }
            }
        }
        return best < std::numeric_limits<double>::max();
    };

    auto fits_with = [&](const Plate &plate, const ArrangePolygon &ap) {
        for (int type : plate.temp_types)
            if (!Print::is_filaments_compatible({ ap.filament_temp_type, type }))
                return false;
        if (params.allow_multi_materials_on_same_plate || plate.extruders.empty())
            return true;
        const std::set<int> mine(ap.extrude_ids.begin(), ap.extrude_ids.end());
        return std::includes(mine.begin(), mine.end(), plate.extruders.begin(), plate.extruders.end()) ||
            std::includes(plate.extruders.begin(), plate.extruders.end(), mine.begin(), mine.end());
    };

    const Vec2d middle(0.5 * size.x(), 0.5 * size.y());
    const bool clear_beds = regions.empty() && on_plate.empty();
    auto fills_bed = [&](const Flat &flat) { return rect_bed && clear_beds && flat.size.x() <= size.x() + 1e-6 && flat.size.y() <= size.y() + 1e-6; };

    auto pack = [&](std::vector<size_t> order, int mode, int start) {
        Solution sol;
        sol.spots.resize(items.size());
        sol.unplaced = 0;
        sol.mode     = mode;
        sol.start    = start;
        std::vector<std::optional<Plate>> plates;
        std::set<std::pair<int, size_t>> hopeless;
        for (size_t i : order) {
            const size_t id    = shape_id[i];
            const Shape &shape = shapes[id];
            Spot spot;
            if (shape.poses.empty()) {
                while (!plates.empty() && !plates.back())
                    plates.pop_back();
                const auto flat = std::find_if(shape.flats.begin(), shape.flats.end(), fills_bed);
                if (flat != shape.flats.end() && plates.size() < MOST_PLATES) {
                    plates.emplace_back(Plate{ Obstacles(1, 1, 1) });
                    plates.back()->full.assign(shapes.size(), 1);
                    spot = { int(plates.size()) - 1, -1, (middle.x() - 0.5 * flat->size.x()) / cell, (middle.y() - 0.5 * flat->size.y()) / cell, flat->angle, flat->min, flat->max };
                }
            }
            for (size_t p = 0; spot.plate < 0 && !shape.poses.empty() && p < MOST_PLATES && !stopped(); ++p) {
                const std::pair<int, size_t> tried(p < kind.size() ? kind[p] : 0, id);
                if (p >= plates.size() || !plates[p]) {
                    if (hopeless.count(tried)) {
                        if (p >= on_plate.size())
                            break;
                        continue;
                    }
                    plates.resize(std::max(plates.size(), p + 1));
                    plates[p] = open_plate(p);
                }
                Plate &plate = *plates[p];
                if (plate.full[id] || !fits_with(plate, items[i]))
                    continue;
                if (find(shape, plate, mode, start, spot) || (!plate.count && p < on_plate.size() && find(shape, open_plate(p, true), mode, start, spot)))
                    spot.plate = int(p);
                else if (plate.count)
                    plate.full[id] = 1;
                else {
                    hopeless.insert(tried);
                    plates[p].reset();
                }
            }
            if (spot.plate < 0) {
                ++sol.unplaced;
                continue;
            }
            Plate &plate = *plates[spot.plate];
            const Vec2d span((unscaled<double>(spot.max.x() - spot.min.x())) / cell, (unscaled<double>(spot.max.y() - spot.min.y())) / cell);
            if (spot.pose >= 0) {
                const Pose &pose = shape.poses[spot.pose];
                plate.items.stamp(pose.stamp, margin + int(spot.x) - pose.stamp_pad, margin + int(spot.y) - pose.stamp_pad);
            }
            plate.x0 = std::min(plate.x0, int(std::floor(spot.x + EDGE_EPS)));
            plate.y0 = std::min(plate.y0, int(std::floor(spot.y + EDGE_EPS)));
            plate.x1 = std::max(plate.x1, int(std::ceil(spot.x + span.x() - EDGE_EPS)));
            plate.y1 = std::max(plate.y1, int(std::ceil(spot.y + span.y() - EDGE_EPS)));
            ++plate.count;
            if (std::find(plate.temp_types.begin(), plate.temp_types.end(), items[i].filament_temp_type) == plate.temp_types.end())
                plate.temp_types.push_back(items[i].filament_temp_type);
            plate.extruders.insert(items[i].extrude_ids.begin(), items[i].extrude_ids.end());
            sol.spots[i] = spot;
        }
        for (size_t p = 0; p < plates.size(); ++p)
            if (plates[p] && plates[p]->count) {
                sol.plates = int(p) + 1;
                sol.colours += plates[p]->extruders.size();
                sol.box += double(plates[p]->x1 - plates[p]->x0) * (plates[p]->y1 - plates[p]->y0);
            }
        sol.order = std::move(order);
        return sol;
    };

    auto ordered = [&](int by, bool group) {
        std::vector<size_t> order(items.size());
        std::iota(order.begin(), order.end(), size_t(0));
        auto key = [&](size_t i) {
            const Shape &s = shapes[shape_id[i]];
            return by == 0 ? s.area : by == 1 ? s.box : by == 2 ? s.longest : s.hull;
        };
        auto colour = [&](size_t i) { return !group || items[i].extrude_ids.empty() ? 0 : items[i].extrude_ids.front(); };
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const ArrangePolygon &p = items[a], &q = items[b];
            return std::make_tuple(-p.priority, -p.first_bed_temp, colour(a), -key(a)) < std::make_tuple(-q.priority, -q.first_bed_temp, colour(b), -key(b));
        });
        return order;
    };
    auto same_class = [&](size_t a, size_t b) { return items[a].priority == items[b].priority && items[a].first_bed_temp == items[b].first_bed_temp; };

    struct Trial { std::vector<size_t> order; int mode, start; };
    std::vector<Trial> trials;
    const bool many = items.size() > 150;
    const bool colours = std::any_of(items.begin(), items.end(), [&](const ArrangePolygon &ap) { return ap.extrude_ids != items.front().extrude_ids; });
    for (int by = 0; by < (many ? 1 : rect_bed ? 4 : 2); ++by)
        for (int mode = 0; mode < MODES; ++mode)
            for (int start = 0; start < (rect_bed ? 1 : 4); ++start)
                for (int group = colours ? 1 : 0; group >= 0; --group)
                    trials.push_back({ ordered(rect_bed ? by : 2 * by, group != 0), mode, start });

    Solution best;
    auto run = [&] {
        std::vector<Solution> found(trials.size());
        auto one = [&](size_t t) { found[t] = pack(std::move(trials[t].order), trials[t].mode, trials[t].start); };
        if (params.parallel)
            tbb::parallel_for(size_t(0), trials.size(), one, tbb::simple_partitioner());
        else
            for (size_t t = 0; t < trials.size(); ++t)
                one(t);
        bool better = false;
        for (Solution &sol : found)
            if (sol < best) {
                best   = std::move(sol);
                better = true;
            }
        trials.clear();
        return better;
    };
    run();

    const ArrangePolygon &head = items.front();
    const bool one_kind = std::all_of(items.begin(), items.end(), [&](const ArrangePolygon &ap) {
        return ap.filament_temp_type == head.filament_temp_type && (params.allow_multi_materials_on_same_plate || ap.extrude_ids == head.extrude_ids);
    });
    if (const Polygon round = Geometry::convex_hull(bed.points); clear_beds && one_kind && (best.plates > 1 || best.unplaced) && std::abs(round.area()) <= std::abs(bed.area()) * 1.0001) {
        double edge = 0.;
        for (const ArrangePolygon &ap : items)
            edge = std::max(edge, edge_of(ap));
        Polygon outer = round;
        outer.translate(-bb.min);
        outer = offset(outer, scaled<float>(0.005)).front();
        const Polygons shrunk = offset(outer, -scaled<float>(edge));
        const Polygon  inner  = shrunk.empty() ? outer : shrunk.front();
        auto rows = [&](int turned, int stack) {
            Solution sol;
            sol.rows     = true;
            sol.unplaced = 0;
            sol.spots.resize(items.size());
            std::vector<const Flat *> flat(items.size());
            for (size_t i = 0; i < items.size(); ++i) {
                const std::vector<Flat> &flats = shapes[shape_id[i]].flats;
                if (flats.empty())
                    continue;
                flat[i] = &flats.front();
                if (turned && flats.size() > 1 && (turned == 1) == (flats[1].size.y() < flats[0].size.y()))
                    flat[i] = &flats[1];
            }
            sol.order.resize(items.size());
            std::iota(sol.order.begin(), sol.order.end(), size_t(0));
            auto tall = [&](size_t i) { return flat[i] ? flat[i]->size.y() : 0.; };
            std::stable_sort(sol.order.begin(), sol.order.end(), [&](size_t a, size_t b) {
                return std::make_tuple(-items[a].priority, -items[a].first_bed_temp, -tall(a)) < std::make_tuple(-items[b].priority, -items[b].first_bed_temp, -tall(b));
            });
            struct Row { double y, h, right, gap, slack; std::vector<size_t> members; };
            std::vector<std::vector<Row>> plates;
            for (size_t i : sol.order) {
                if (!flat[i]) {
                    ++sol.unplaced;
                    continue;
                }
                const double w = flat[i]->size.x(), h = flat[i]->size.y(), gap = gap_of(items[i]), low = middle.y() - 0.5 * h;
                auto width = [&](const Polygon &p, double y) { const auto [lo, hi] = chord(p, y, y + h); return hi - lo; };
                const bool snug = width(inner, low) < w || low < edge || low + h > size.y() - edge;
                const Polygon &room = snug ? outer : inner;
                const double under = snug ? 0. : edge;
                Spot spot;
                auto put = [&](Row &row, size_t p) {
                    const auto [lo, hi] = chord(room, row.y, row.y + h);
                    const double x = std::max(lo, row.members.empty() ? lo : row.right + row.gap + gap);
                    if (h > row.h + 1e-9 || row.y < under - 0.006 || row.y + h > size.y() - under + 0.006 || x + w > hi + 1e-9)
                        return false;
                    spot = { int(p), -1, x / cell, row.y / cell, flat[i]->angle, flat[i]->min, flat[i]->max };
                    row.slack = std::min(row.members.empty() ? std::numeric_limits<double>::max() : row.slack, hi - x - w);
                    row.right = x + w;
                    row.gap   = gap;
                    row.members.push_back(i);
                    return true;
                };
                for (size_t p = 0; spot.plate < 0 && p < MOST_PLATES; ++p) {
                    const bool fresh = p == plates.size();
                    if (fresh)
                        plates.emplace_back();
                    for (Row &row : plates[p])
                        if (put(row, p))
                            break;
                    if (spot.plate < 0) {
                        const double pitch = h + 2. * gap;
                        Row row{ plates[p].empty() ? (snug ? low : stack ? middle.y() - 0.5 * (stack * pitch - 2. * gap) : under) : plates[p].back().y + plates[p].back().h + 2. * most, h, 0., 0., 0., {} };
                        if (put(row, p))
                            plates[p].push_back(std::move(row));
                    }
                    if (fresh && spot.plate < 0) {
                        plates.pop_back();
                        break;
                    }
                }
                if (spot.plate < 0)
                    ++sol.unplaced;
                else
                    sol.spots[i] = spot;
            }
            for (const std::vector<Row> &plate : plates)
                for (const Row &row : plate)
                    for (size_t i : row.members)
                        sol.spots[i].x += rect_bed ? 0. : 0.5 * row.slack / cell;
            sol.plates = int(plates.size());
            return sol;
        };
        for (int turned = 0; turned < (params.allow_rotations ? 3 : 1); ++turned)
            for (int stack = 0; stack < (rect_bed ? 1 : 9); ++stack)
                if (Solution sol = rows(turned, stack); std::make_tuple(sol.unplaced, sol.plates) < std::make_tuple(best.unplaced, best.plates))
                    best = std::move(sol);
    }

    std::mt19937 rng(1);
    for (int round = 0; round < (many || best.plates < 2 ? 1 : 2) && items.size() > 2 && !stopped(); ++round) {
        for (int t = 0; t < 12; ++t) {
            std::vector<size_t> order = best.order;
            if (best.plates > 1 && t < 4) {
                std::stable_partition(order.begin(), order.end(), [&](size_t i) { return best.spots[i].plate != 0 && same_class(i, order.front()); });
            } else
                for (int swaps = 1 + int(rng() % 4); swaps > 0; --swaps) {
                    const size_t from = rng() % order.size(), to = rng() % order.size();
                    if (same_class(order[from], order[to])) {
                        const size_t moved_item = order[from];
                        order.erase(order.begin() + from);
                        order.insert(order.begin() + to, moved_item);
                        if (!std::is_sorted(order.begin(), order.end(), [&](size_t a, size_t b) {
                                return std::make_tuple(-items[a].priority, -items[a].first_bed_temp) < std::make_tuple(-items[b].priority, -items[b].first_bed_temp);
                            })) {
                            order = best.order;
                            break;
                        }
                    }
                }
            trials.push_back({ std::move(order), t < 4 ? t : best.mode, best.start });
        }
        run();
    }

    auto place = [&](size_t i, const Vec2crd &shift) {
        const Spot &spot = best.spots[i];
        return Vec2crd(bb.min.x() + scaled<coord_t>(spot.x * cell) - spot.min.x() + shift.x(), bb.min.y() + scaled<coord_t>(spot.y * cell) - spot.min.y() + shift.y());
    };
    std::vector<Vec2crd> shifts(best.plates, Vec2crd(0, 0));
    if (params.do_final_align)
        for (int p = 0; p < best.plates; ++p) {
            std::vector<size_t> members;
            BoundingBox pile;
            for (size_t i = 0; i < items.size(); ++i)
                if (best.spots[i].plate == p) {
                    members.push_back(i);
                    const Vec2crd at = place(i, { 0, 0 });
                    pile.merge(Point(best.spots[i].min + at));
                    pile.merge(Point(best.spots[i].max + at));
                }
            if (members.empty())
                continue;
            const Vec2d goal(bb.min.x() + params.align_center.x() * bb.size().x() - 0.5 * (double(pile.min.x()) + pile.max.x()),
                             bb.min.y() + params.align_center.y() * bb.size().y() - 0.5 * (double(pile.min.y()) + pile.max.y()));
            if (rect_bed && regions.empty() && size_t(p) >= on_plate.size()) {
                shifts[p] = { std::clamp(coord_t(goal.x()), bb.min.x() - pile.min.x(), bb.max.x() - pile.max.x()),
                              std::clamp(coord_t(goal.y()), bb.min.y() - pile.min.y(), bb.max.y() - pile.max.y()) };
                continue;
            }
            if (best.rows)
                continue;
            const Plate empty = open_plate(size_t(p));
            auto clear = [&](int dx, int dy) {
                return std::all_of(members.begin(), members.end(), [&](size_t i) {
                    const Spot &spot = best.spots[i];
                    const Pose &pose = shapes[shape_id[i]].poses[spot.pose];
                    const int x = int(spot.x) + dx, y = int(spot.y) + dy;
                    if (x < 0 || y < 0 || x + pose.w > W || y + pose.h > H || !(pose.allowed.row(y)[x >> 6] >> (x & 63) & 1))
                        return false;
                    return std::all_of(pose.test.begin(), pose.test.end(), [&](const Run &r) {
                        uint64_t hit = 0;
                        empty.items.block(&hit, 1, r, margin + x - pose.pad, margin + y - pose.pad);
                        return (hit & 1) == 0;
                    });
                });
            };
            const Vec2d cells = goal * SCALING_FACTOR / cell;
            double nearest = cells.squaredNorm();
            for (int a = 0; a <= 16; ++a)
                for (int b = 0; b <= 16; ++b) {
                    const int dx = int(std::lround(cells.x() * a / 16)), dy = int(std::lround(cells.y() * b / 16));
                    const double left = (cells - Vec2d(dx, dy)).squaredNorm();
                    if (left < nearest - 1e-9 && clear(dx, dy)) {
                        nearest   = left;
                        shifts[p] = { scaled<coord_t>(dx * cell), scaled<coord_t>(dy * cell) };
                    }
                }
        }

    unsigned done = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        ArrangePolygon &ap = items[i];
        const Spot &spot = best.spots[i];
        ap.bed_idx = spot.plate < 0 ? UNARRANGED : spot.plate;
        if (spot.plate < 0)
            continue;
        ap.translation = place(i, shifts[spot.plate]);
        ap.rotation    = spot.angle;
        ap.itemid      = int(i);
        if (params.progressind)
            params.progressind(++done, ap.name);
        if (params.on_packed)
            params.on_packed(ap);
    }
    return true;
}

}}
