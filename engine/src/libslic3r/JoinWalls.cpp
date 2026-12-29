#include "JoinWalls.hpp"

#include "AABBTreeLines.hpp"
#include "BoundingBox.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>

namespace Slic3r {

namespace {

constexpr double SampleStep  = 0.3;
constexpr size_t FewestHoles = 3;
constexpr double CutShare    = 0.5;

struct Ring
{
    size_t                              index = 0;
    bool                                hole_face = false;
    bool                                slow = false;
    Points                              pts;
    std::vector<const ExtrusionPath *>  src;
    std::vector<double>                 at;
    BoundingBox                         box;
    AABBTreeLines::LinesDistancer<Line> tree;
    std::vector<double>                 cuts;

    double length() const { return at.back(); }
    double wrap(double t) const { t = std::fmod(t, length()); return t < 0. ? t + length() : t; }
    size_t segment(double t) const
    {
        const size_t i = std::upper_bound(at.begin(), at.end(), wrap(t)) - at.begin();
        return std::clamp<size_t>(i, 1, pts.size()) - 1;
    }
    Vec2d vertex(size_t i) const { return pts[i % pts.size()].cast<double>(); }
    Vec2d tangent(size_t i) const { return (vertex(i + 1) - vertex(i)).normalized(); }
    Vec2d point(double t) const
    {
        const size_t i = segment(t);
        return vertex(i) + tangent(i) * (wrap(t) - at[i]);
    }
    double apart(double a, double b) const { const double d = wrap(a - b); return std::min(d, length() - d); }
};

struct Spot { double a, b, gap, half; };
struct Side { size_t a, b; bool same_way; std::vector<Spot> spots; double turn; };
struct Join { size_t a, b; double ta, tb, half; bool same_way; };
struct Node { Vec2d p; const ExtrusionPath *src; bool slow; bool bridge; };

double spacing(const ExtrusionPath &p) { return scale_(p.width - p.height * (1. - 0.25 * PI)); }
double frac(double v) { return v - std::floor(v); }

bool make_ring(const ExtrusionEntity &entity, size_t index, double small_length, Ring &ring)
{
    const auto *loop = dynamic_cast<const ExtrusionLoop *>(&entity);
    if (loop == nullptr || loop->paths.empty() || loop->print_after_infill || loop->brick || loop->brick_raise > 0.f || !loop->pile.empty())
        return false;
    const bool hole = (loop->loop_role() & elrHole) == elrHole;
    for (const ExtrusionPath &path : loop->paths) {
        if ((path.role() != erPerimeter && (path.role() != erExternalPerimeter || !hole)) || path.nonplanar_source || path.z_contoured || path.is_force_no_extrusion())
            return false;
        for (size_t i = 0; i + 1 < path.polyline.points.size(); ++i) {
            const Point p = path.polyline.points[i].to_point();
            if (path.polyline.points[i].z() != 0)
                return false;
            if (!ring.pts.empty() && ring.pts.back() == p)
                continue;
            ring.pts.emplace_back(p);
            ring.src.emplace_back(&path);
        }
    }
    if (ring.pts.size() < 3 || ring.pts.front() == ring.pts.back())
        return false;
    ring.index     = index;
    ring.hole_face = loop->paths.front().role() == erExternalPerimeter;
    ring.at.assign(1, 0.);
    Lines lines;
    for (size_t i = 0; i < ring.pts.size(); ++i) {
        ring.at.emplace_back(ring.at.back() + (ring.vertex(i + 1) - ring.vertex(i)).norm());
        lines.emplace_back(ring.pts[i], ring.pts[(i + 1) % ring.pts.size()]);
    }
    ring.slow = ring.length() <= small_length;
    ring.box   = BoundingBox(ring.pts);
    ring.tree  = AABBTreeLines::LinesDistancer<Line>(std::move(lines));
    return true;
}

void touching_sides(const std::vector<Ring> &rings, size_t ia, size_t ib, std::vector<Side> &out)
{
    const Ring  &a = rings[ia], &b = rings[ib];
    const double reach = 1.4 * scale_(std::max(a.src.front()->width, b.src.front()->width));
    BoundingBox  zone  = b.box;
    zone.offset(reach);
    if (!zone.overlap(a.box))
        return;
    Side side{ ia, ib, false, {}, 0. };
    auto close = [&] {
        if (!side.spots.empty())
            out.emplace_back(side);
        side.spots.clear();
    };
    for (size_t i = 0; i < a.pts.size(); ++i) {
        const double len = a.at[i + 1] - a.at[i];
        const int    n   = std::max(1, int(std::ceil(len / scale_(SampleStep))));
        for (int k = 0; k < n; ++k) {
            const double ta = a.at[i] + len * (k + 0.5) / n;
            const Vec2d  p  = a.point(ta);
            if (!zone.contains(Point(p.cast<coord_t>()))) {
                close();
                continue;
            }
            const auto [gap, j, foot] = b.tree.distance_from_lines_extra<false>(Point(p.cast<coord_t>()));
            const double pitch = 0.5 * (spacing(*a.src[i]) + spacing(*b.src[j]));
            const double dot   = a.tangent(i).dot(b.tangent(j));
            const double tb    = b.at[j] + (Vec2d(foot) - b.vertex(j)).norm();
            const double half  = 0.5 * std::max(double(gap), pitch);
            const bool   same  = dot > 0.;
            bool         ok    = gap > 0.7 * pitch && gap < reach && std::abs(dot) > 0.95;
            if (ok) {
                const Vec2d  a0 = a.point(ta - half), a1 = a.point(ta + half);
                const Vec2d  b0 = b.point(same ? tb - half : tb + half), b1 = b.point(same ? tb + half : tb - half);
                const double g0 = (a0 - b0).norm(), g1 = (a1 - b1).norm();
                ok = (a1 - a0).norm() > 1.94 * half && (b1 - b0).norm() > 1.94 * half && std::max(g0, g1) < 1.1 * reach && std::min(g0, g1) > 0.65 * pitch;
            }
            if (!ok || (!side.spots.empty() && (same != side.same_way || b.apart(tb, side.spots.back().b) > scale_(3. * SampleStep))))
                close();
            if (ok) {
                side.same_way = same;
                side.spots.push_back({ ta, tb, double(gap), half });
            }
        }
    }
    close();
}

struct Walker
{
    const std::vector<Ring>                    &rings;
    const std::vector<std::vector<const Join *>> &joins;
    std::vector<Node>                           nodes;

    void along(const Ring &r, double from, double dist, int dir)
    {
        size_t i = r.segment(from);
        nodes.push_back({ r.point(from), r.src[i], r.slow, false });
        double left = dist - (dir > 0 ? r.at[i + 1] - r.wrap(from) : r.wrap(from) - r.at[i]);
        while (left > 0.) {
            const Vec2d corner = r.vertex(dir > 0 ? i + 1 : i);
            i = dir > 0 ? (i + 1) % r.pts.size() : (i + r.pts.size() - 1) % r.pts.size();
            nodes.push_back({ corner, r.src[i], r.slow, false });
            left -= r.at[i + 1] - r.at[i];
        }
        nodes.push_back({ r.point(from + dir * dist), r.src[i], r.slow, false });
    }

    struct Frame
    {
        size_t                                       ring;
        double                                       start;
        int                                          dir;
        const Join                                  *entry;
        std::vector<std::pair<double, const Join *>> stops;
        size_t                                       next = 0;
        double                                       done = 0.;
    };

    Frame enter(size_t ring, double start, int dir, const Join *entry) const
    {
        Frame f{ ring, start, dir, entry, {} };
        for (const Join *j : joins[ring])
            if (j != entry)
                f.stops.emplace_back(rings[ring].wrap(dir * ((j->a == ring ? j->ta : j->tb) - start)), j);
        std::sort(f.stops.begin(), f.stops.end());
        return f;
    }

    void walk(size_t ring, double start)
    {
        std::vector<Frame> stack{ this->enter(ring, start, 1, nullptr) };
        while (!stack.empty()) {
            Frame      &f = stack.back();
            const Ring &r = rings[f.ring];
            if (f.next < f.stops.size()) {
                const auto [dist, j] = f.stops[f.next++];
                this->along(r, f.start + f.dir * f.done, dist - j->half - f.done, f.dir);
                nodes.back().bridge = true;
                f.done = dist + j->half;
                const bool from_a = j->a == f.ring;
                const int  turn   = j->same_way ? -f.dir : f.dir;
                stack.emplace_back(this->enter(from_a ? j->b : j->a, (from_a ? j->tb : j->ta) + turn * j->half, turn, j));
            } else {
                const double end = r.length() - (f.entry ? 2. * f.entry->half : 0.);
                if (end > f.done)
                    this->along(r, f.start + f.dir * f.done, end - f.done, f.dir);
                if (f.entry)
                    nodes.back().bridge = true;
                stack.pop_back();
            }
        }
    }
};

} // namespace

std::vector<JoinedWalls> join_touching_hole_walls(const std::vector<const ExtrusionEntity *> &walls, size_t layer_id, double small_length, const Point &from)
{
    std::vector<JoinedWalls> out;
    std::vector<Ring>        rings;
    size_t                   faces = 0;
    for (size_t i = 0; i < walls.size(); ++i)
        if (Ring ring; make_ring(*walls[i], i, small_length, ring)) {
            faces += ring.hole_face;
            rings.emplace_back(std::move(ring));
        }
    if (faces < FewestHoles)
        return out;

    std::vector<Side> sides;
    std::vector<size_t> by_left(rings.size());
    std::iota(by_left.begin(), by_left.end(), size_t(0));
    std::sort(by_left.begin(), by_left.end(), [&rings](size_t l, size_t r) { return rings[l].box.min.x() < rings[r].box.min.x(); });
    double widest = 0.;
    for (const Ring &ring : rings)
        widest = std::max<double>(widest, ring.src.front()->width);
    const coord_t reach = coord_t(1.4 * scale_(widest)) + 1;
    std::vector<std::pair<size_t, size_t>> pairs;
    for (size_t i = 0; i < by_left.size(); ++i)
        for (size_t j = i + 1; j < by_left.size() && rings[by_left[j]].box.min.x() <= rings[by_left[i]].box.max.x() + reach; ++j)
            if (const BoundingBox &l = rings[by_left[i]].box, &r = rings[by_left[j]].box; r.min.y() <= l.max.y() + reach && l.min.y() <= r.max.y() + reach)
                pairs.emplace_back(std::minmax(by_left[i], by_left[j]));
    std::sort(pairs.begin(), pairs.end());
    for (const auto &[a, b] : pairs)
        touching_sides(rings, a, b, sides);
    for (Side &side : sides) {
        const Vec2d mid = unscale<double>(1.) * rings[side.a].point(side.spots[side.spots.size() / 2].a);
        side.turn = frac(0.1271 * mid.x() + 0.3117 * mid.y() + 0.6180339887 * double(layer_id));
    }
    std::stable_sort(sides.begin(), sides.end(), [](const Side &l, const Side &r) { return l.turn < r.turn; });

    std::vector<size_t> group(rings.size());
    std::iota(group.begin(), group.end(), size_t(0));
    auto root = [&group](size_t i) {
        while (group[i] != i)
            i = group[i] = group[group[i]];
        return i;
    };
    std::vector<Join> joins;
    for (const Side &side : sides) {
        const size_t ra = root(side.a), rb = root(side.b);
        if (ra == rb || (!side.same_way && side.turn >= CutShare))
            continue;
        Ring        &a = rings[side.a], &b = rings[side.b];
        const double room = 3. * scale_(a.src.front()->width);
        const size_t n    = side.spots.size();
        const double along = frac(0.3819660113 * double(layer_id) + side.turn);
        size_t       want  = size_t(n * (side.same_way ? 0.1 + 0.8 * along : 0.35 + 0.3 * along));
        if (n * SampleStep < 1.5)
            want = std::min_element(side.spots.begin(), side.spots.end(), [](const Spot &l, const Spot &r) { return l.gap < r.gap; }) - side.spots.begin();
        const Spot *best = nullptr;
        for (size_t d = 0; d < n && best == nullptr; ++d)
            for (int s : { 1, -1 }) {
                const ptrdiff_t k = ptrdiff_t(want) + s * ptrdiff_t(d);
                if (k < 0 || k >= ptrdiff_t(n))
                    continue;
                const Spot &spot = side.spots[k];
                if (std::all_of(a.cuts.begin(), a.cuts.end(), [&](double t) { return a.apart(t, spot.a) > room; }) &&
                    std::all_of(b.cuts.begin(), b.cuts.end(), [&](double t) { return b.apart(t, spot.b) > room; })) {
                    best = &spot;
                    break;
                }
            }
        if (best == nullptr || a.length() < 2. * room || b.length() < 2. * room)
            continue;
        group[ra] = rb;
        a.cuts.emplace_back(best->a);
        b.cuts.emplace_back(best->b);
        joins.push_back({ side.a, side.b, best->a, best->b, best->half, side.same_way });
    }

    std::map<size_t, std::vector<size_t>> groups;
    for (size_t i = 0; i < rings.size(); ++i)
        groups[root(i)].emplace_back(i);
    std::vector<std::vector<const Join *>> at(rings.size());
    for (const Join &j : joins) {
        at[j.a].emplace_back(&j);
        at[j.b].emplace_back(&j);
    }
    for (const auto &[id, members] : groups) {
        if (std::count_if(members.begin(), members.end(), [&rings](size_t i) { return rings[i].hole_face; }) < ptrdiff_t(FewestHoles))
            continue;
        Walker      walker{ rings, at, {} };
        const Join *j = at[members.front()].front();
        walker.walk(members.front(), (j->a == members.front() ? j->ta : j->tb) + j->half);
        std::vector<Node> &nodes = walker.nodes;
        size_t             start = 0;
        double             best  = std::numeric_limits<double>::max();
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].bridge)
                if (const double d = (nodes[i].p - from.cast<double>()).squaredNorm(); d < best)
                    best = d, start = i;
        const Vec2d mid = 0.5 * (nodes[start].p + nodes[(start + 1) % nodes.size()].p);
        Node        head = nodes[start];
        head.p = mid;
        std::rotate(nodes.begin(), nodes.begin() + (start + 1) % nodes.size(), nodes.end());
        nodes.insert(nodes.begin(), head);
        nodes.push_back(head);

        JoinedWalls joined;
        for (size_t i : members)
            joined.members.emplace_back(rings[i].index);
        joined.first = *std::min_element(joined.members.begin(), joined.members.end());
        for (size_t i = 0; i + 1 < nodes.size(); ++i) {
            const Point  p(nodes[i].p.cast<coord_t>()), q(nodes[i + 1].p.cast<coord_t>());
            if (p == q)
                continue;
            const ExtrusionPath &src = *nodes[i].src;
            if (joined.paths.empty() || joined.slow.back() != nodes[i].slow || joined.paths.back().role() != src.role() || joined.paths.back().width != src.width ||
                joined.paths.back().height != src.height || joined.paths.back().mm3_per_mm != src.mm3_per_mm) {
                joined.paths.emplace_back(Polyline3(Points3{ Point3(p) }), src);
                joined.slow.emplace_back(nodes[i].slow);
            }
            joined.paths.back().polyline.points.emplace_back(q);
        }
        out.emplace_back(std::move(joined));
    }
    return out;
}

} // namespace Slic3r
