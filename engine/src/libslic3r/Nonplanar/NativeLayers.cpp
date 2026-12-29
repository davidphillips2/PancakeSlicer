#include "NativeLayers.hpp"
#include "libslic3r/Nonplanar/Research.hpp"

#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/libslic3r.h"

#include <Eigen/Geometry>
#include <math.h>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Slic3r::Nonplanar::Native {

namespace {

using Edge = std::pair<int, int>;
inline Edge edge(int a, int b) { return a < b ? Edge(a, b) : Edge(b, a); }
struct EdgeHash
{
    size_t operator()(const Edge &e) const { return std::hash<uint64_t>()((uint64_t(uint32_t(e.first)) << 32) | uint32_t(e.second)); }
};

}

indexed_triangle_set refine(indexed_triangle_set its, double max_len)
{
    const float          max2 = float(max_len * max_len);
    for (int pass = 0; pass < 24; ++pass) {
        std::vector<unsigned char> split(its.indices.size(), 0);
        tbb::parallel_for(tbb::blocked_range<size_t>(0, split.size(), 4096), [&](const tbb::blocked_range<size_t> &range) {
            for (size_t t = range.begin(); t < range.end(); ++t)
                for (int i = 0; i < 3; ++i)
                    if ((its.vertices[its.indices[t][i]] - its.vertices[its.indices[t][(i + 1) % 3]]).squaredNorm() > max2)
                        split[t] |= 1 << i;
        });
        std::unordered_map<Edge, int, EdgeHash> mid;
        size_t split_cnt = 0;
        for (size_t t = 0; t < split.size(); ++t)
            if (split[t])
                split_cnt += ((split[t] & 1) != 0) + ((split[t] & 2) != 0) + ((split[t] & 4) != 0);
        if (split_cnt == 0)
            break;
        mid.reserve(split_cnt);
        for (size_t t = 0; t < split.size(); ++t) {
            const unsigned char s = split[t];
            if (!s) continue;
            const stl_triangle_vertex_indices &f = its.indices[t];
            if (s & 1) mid.emplace(edge(f[0], f[1]), -1);
            if (s & 2) mid.emplace(edge(f[1], f[2]), -1);
            if (s & 4) mid.emplace(edge(f[2], f[0]), -1);
        }
        for (auto &[e, id] : mid) {
            id = int(its.vertices.size());
            its.vertices.push_back(0.5f * (its.vertices[e.first] + its.vertices[e.second]));
        }
        std::vector<stl_triangle_vertex_indices> middles(its.indices.size(), stl_triangle_vertex_indices(-1, -1, -1));
        tbb::parallel_for(tbb::blocked_range<size_t>(0, split.size(), 1024), [&](const tbb::blocked_range<size_t> &range) {
            for (size_t t = range.begin(); t < range.end(); ++t)
                for (int i = 0; i < 3; ++i)
                    if (split[t] & (1 << i))
                        middles[t][i] = mid.find(edge(its.indices[t][i], its.indices[t][(i + 1) % 3]))->second;
        });
        std::vector<stl_triangle_vertex_indices> out;
        out.reserve(its.indices.size() * 2);
        for (size_t t = 0; t < its.indices.size(); ++t) {
            const stl_triangle_vertex_indices &f = its.indices[t], &m = middles[t];
            const int n = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
            if (n == 0) {
                out.push_back(f);
            } else if (n == 3) {
                out.emplace_back(f[0], m[0], m[2]);
                out.emplace_back(m[0], f[1], m[1]);
                out.emplace_back(m[2], m[1], f[2]);
                out.emplace_back(m[0], m[1], m[2]);
            } else {
                int r = 0;
                while (m[r] < 0)
                    ++r;
                const int v0 = f[r], v1 = f[(r + 1) % 3], v2 = f[(r + 2) % 3];
                const int m0 = m[r], m1 = m[(r + 1) % 3], m2 = m[(r + 2) % 3];
                if (n == 1) {
                    out.emplace_back(v0, m0, v2);
                    out.emplace_back(m0, v1, v2);
                } else if (m1 >= 0) {
                    out.emplace_back(v0, m0, v2);
                    out.emplace_back(m0, v1, m1);
                    out.emplace_back(m0, m1, v2);
                } else {
                    out.emplace_back(v0, m0, m2);
                    out.emplace_back(m0, v1, v2);
                    out.emplace_back(m0, v2, m2);
                }
            }
        }
        its.indices = std::move(out);
    }
    return its;
}

namespace {

std::shared_ptr<const indexed_triangle_set> refined(const indexed_triangle_set &mesh, double max_len)
{
    struct Last { indexed_triangle_set mesh; double max_len = 0.; std::shared_ptr<const indexed_triangle_set> out; };
    static std::mutex mutex;
    static Last       last;
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (last.out && last.max_len == max_len && last.mesh.vertices == mesh.vertices && last.mesh.indices == mesh.indices)
            return last.out;
    }
    auto out = std::make_shared<const indexed_triangle_set>(refine(mesh, max_len));
    const std::lock_guard<std::mutex> lock(mutex);
    last = { mesh, max_len, out };
    return out;
}

Vec3d edge_crossing(const LayerField &field, double level, Vec3d a, Vec3d b, double fa, double fb, double eps)
{
    const double eps2 = eps * eps;
    for (int i = 0; i < 40; ++i) {
        const double t = std::clamp(fa / (fa - fb), 0.05, 0.95);
        const Vec3d  p = a + t * (b - a);
        if ((b - a).squaredNorm() < eps2)
            return p;
        const double fp = field.phi(p) - level;
        if (std::abs(fp) < 1e-9)
            return p;
        if ((fp < 0.) == (fa < 0.)) {
            a  = p;
            fa = fp;
        } else {
            b  = p;
            fb = fp;
        }
    }
    return a + (fa / (fa - fb)) * (b - a);
}

std::vector<std::vector<Vec3d>> contours(const indexed_triangle_set &its, const std::vector<double> &phi, const LayerField &field,
                                         double level, double eps, const uint32_t *tri_begin, const uint32_t *tri_end)
{
    if (tri_begin == tri_end)
        return {};
    struct Seg
    {
        Edge  to;
        Vec3d a;
    };
    auto f = [&](int v) {
        const double d = phi[size_t(v)] - level;
        return d == 0. ? 1e-12 : d;
    };
    std::unordered_map<Edge, Seg, EdgeHash> by_from;
    by_from.reserve(size_t(tri_end - tri_begin) * 2);
    for (const uint32_t *tp = tri_begin; tp != tri_end; ++tp) {
        const stl_triangle_vertex_indices &t = its.indices[*tp];
        const bool b0 = phi[size_t(t[0])] < level;
        const bool b1 = phi[size_t(t[1])] < level;
        const bool b2 = phi[size_t(t[2])] < level;
        const int below = int(b0) + int(b1) + int(b2);
        if (below == 0 || below == 3)
            continue;
        const bool ba[3] = { b0, b1, b2 };
        Edge e0, e1;
        for (int i = 0; i < 3; ++i) {
            const int ni = i == 2 ? 0 : i + 1;
            if (!ba[i] && ba[ni])
                e0 = edge(t[i], t[ni]);
            else if (ba[i] && !ba[ni])
                e1 = edge(t[i], t[ni]);
        }
        if (by_from.find(e0) == by_from.end()) {
            const Vec3d p0 = edge_crossing(field, level, its.vertices[e0.first].cast<double>(), its.vertices[e0.second].cast<double>(),
                                           f(e0.first), f(e0.second), eps);
            by_from.emplace(e0, Seg{ e1, p0 });
        }
    }
    std::vector<std::vector<Vec3d>> loops;
    while (!by_from.empty()) {
        auto               it    = by_from.begin();
        const Edge         start = it->first;
        std::vector<Vec3d> loop;
        Edge               at = start;
        while (true) {
            auto s = by_from.find(at);
            if (s == by_from.end())
                break;
            loop.push_back(s->second.a);
            at = s->second.to;
            by_from.erase(s);
            if (at == start)
                break;
        }
        if (loop.size() >= 3)
            loops.push_back(std::move(loop));
    }
    return loops;
}

Polygon project(const std::vector<Vec3d> &loop, const Vec3d &o, const Vec3d &u, const Vec3d &v)
{
    Polygon p;
    p.points.reserve(loop.size());
    for (const Vec3d &q : loop)
        p.points.emplace_back(scaled<coord_t>((q - o).dot(u)), scaled<coord_t>((q - o).dot(v)));
    return p;
}

}

std::pair<Vec3d, Vec3d> frame(const Vec3d &n)
{
    if (n.z() > 1. - 1e-12)
        return { Vec3d::UnitX(), Vec3d::UnitY() };
    Vec3d u = Vec3d::UnitZ().cross(n);
    u       = u.squaredNorm() < 1e-18 ? Vec3d::UnitX() : u.normalized();
    return { u, n.cross(u).normalized() };
}

std::vector<Layer> extract_layers(const indexed_triangle_set &mesh, const LayerField &field, const std::vector<double> &levels,
                                  const Params &params)
{
    const std::shared_ptr<const indexed_triangle_set> fine = refined(mesh, params.mesh_edge_max);
    const indexed_triangle_set &its = *fine;
    std::vector<double>        phi(its.vertices.size());
    tbb::parallel_for(tbb::blocked_range<size_t>(0, phi.size()), [&](const tbb::blocked_range<size_t> &r) {
        for (size_t i = r.begin(); i < r.end(); ++i)
            phi[i] = field.phi(its.vertices[i].cast<double>());
    });
    std::vector<Layer> layers(levels.size());
    std::vector<std::pair<double, uint32_t>> sorted_levels;
    sorted_levels.reserve(levels.size());
    for (size_t k = 0; k < levels.size(); ++k)
        sorted_levels.emplace_back(levels[k], uint32_t(k));
    std::sort(sorted_levels.begin(), sorted_levels.end());
    std::vector<double> sorted_vals(levels.size());
    for (size_t i = 0; i < levels.size(); ++i)
        sorted_vals[i] = sorted_levels[i].first;
    std::vector<uint32_t> tri_k0(its.indices.size(), 0), tri_k1(its.indices.size(), 0);
    std::vector<size_t> counts(levels.size() + 1, 0);
    for (size_t ti = 0; ti < its.indices.size(); ++ti) {
        const stl_triangle_vertex_indices &t = its.indices[ti];
        const double p0 = phi[size_t(t[0])], p1 = phi[size_t(t[1])], p2 = phi[size_t(t[2])];
        const double pmin = std::min({ p0, p1, p2 }), pmax = std::max({ p0, p1, p2 });
        if (pmin == pmax)
            continue;
        const size_t k0 = size_t(std::upper_bound(sorted_vals.begin(), sorted_vals.end(), pmin) - sorted_vals.begin());
        const size_t k1 = size_t(std::upper_bound(sorted_vals.begin() + std::ptrdiff_t(k0), sorted_vals.end(), pmax) - sorted_vals.begin());
        tri_k0[ti] = uint32_t(k0);
        tri_k1[ti] = uint32_t(k1);
        for (size_t s = k0; s < k1; ++s)
            ++counts[sorted_levels[s].second + 1];
    }
    for (size_t k = 0; k < levels.size(); ++k)
        counts[k + 1] += counts[k];
    std::vector<uint32_t> level_tris(counts.back());
    std::vector<size_t> cursor(counts.begin(), counts.end() - 1);
    for (size_t ti = 0; ti < its.indices.size(); ++ti) {
        const uint32_t k0 = tri_k0[ti], k1 = tri_k1[ti];
        for (uint32_t s = k0; s < k1; ++s) {
            const uint32_t k = sorted_levels[s].second;
            level_tris[cursor[k]++] = uint32_t(ti);
        }
    }
    tbb::parallel_for(tbb::blocked_range<size_t>(0, levels.size()), [&](const tbb::blocked_range<size_t> &r) {
        for (size_t k = r.begin(); k < r.end(); ++k) {
            Layer &layer = layers[k];
            layer.level  = levels[k];
            std::vector<std::vector<Vec3d>> loops = contours(its, phi, field, levels[k], params.eps,
                                                             level_tris.data() + counts[k], level_tris.data() + counts[k + 1]);
            if (loops.empty())
                continue;
            if (params.fixed_head) {
                Piece piece;
                Polygons polys;
                for (const std::vector<Vec3d> &l : loops)
                    polys.push_back(project(l, piece.o, Vec3d::UnitX(), Vec3d::UnitY()));
                piece.domain = union_ex(polys);
                piece.loops  = std::move(loops);
                layer.pieces.push_back(std::move(piece));
                continue;
            }
            auto mean_normal = [&field](const std::vector<const std::vector<Vec3d> *> &ls) {
                Vec3d g = Vec3d::Zero();
                for (const std::vector<Vec3d> *l : ls)
                    for (const Vec3d &q : *l) {
                        const Vec3d d = field.gradient(q);
                        if (d.squaredNorm() > 1e-24)
                            g += d.normalized();
                    }
                return g.squaredNorm() < 1e-24 ? Vec3d(Vec3d::UnitZ()) : Vec3d(g.normalized());
            };
            auto centroid = [](const std::vector<const std::vector<Vec3d> *> &ls) {
                Vec3d  c = Vec3d::Zero();
                size_t n = 0;
                for (const std::vector<Vec3d> *l : ls)
                    for (const Vec3d &q : *l) {
                        c += q;
                        ++n;
                    }
                return n ? Vec3d(c / double(n)) : Vec3d(Vec3d::Zero());
            };
            std::vector<const std::vector<Vec3d> *> all;
            for (const std::vector<Vec3d> &l : loops)
                all.push_back(&l);
            const Vec3d n0 = mean_normal(all), o0 = centroid(all);
            const auto [u0, v0] = frame(n0);
            Polygons polys;
            for (const std::vector<Vec3d> &l : loops)
                polys.push_back(project(l, o0, u0, v0));
            const ExPolygons comps = union_ex(polys);
            auto boundary_dist = [](const Polygon &b, const Point &p) {
                double d = std::numeric_limits<double>::max();
                for (size_t j = 0; j < b.points.size(); ++j)
                    d = std::min(d, Line(b.points[j], b.points[(j + 1) % b.points.size()]).distance_to(p));
                return d;
            };
            std::vector<std::vector<const std::vector<Vec3d> *>> members(comps.size());
            for (size_t i = 0; i < loops.size(); ++i) {
                const Point &p    = polys[i].points.front();
                size_t       best = 0;
                double       dmin = std::numeric_limits<double>::max();
                for (size_t c = 0; c < comps.size(); ++c) {
                    double d = boundary_dist(comps[c].contour, p);
                    for (const Polygon &h : comps[c].holes)
                        d = std::min(d, boundary_dist(h, p));
                    if (d < dmin) {
                        dmin = d;
                        best = c;
                    }
                }
                if (!comps.empty())
                    members[best].push_back(&loops[i]);
            }
            for (size_t c = 0; c < comps.size(); ++c) {
                if (members[c].empty())
                    continue;
                Piece piece;
                piece.n             = mean_normal(members[c]);
                piece.o             = centroid(members[c]);
                const auto [u, v]   = frame(piece.n);
                Polygons own;
                for (const std::vector<Vec3d> *l : members[c]) {
                    own.push_back(project(*l, piece.o, u, v));
                    piece.loops.push_back(*l);
                }
                piece.domain = union_ex(own);
                layer.pieces.push_back(std::move(piece));
            }
        }
    });
    return layers;
}

Vec3d lift(const Piece &piece, const Vec2d &plane_pt, const LayerField &field, double level)
{
    if (piece.n.z() > 1. - 1e-12) {
        const Vec2d xy = plane_pt + piece.o.head<2>();
        return Vec3d(xy.x(), xy.y(), field.z_at(xy, level));
    }
    const auto [u, v] = frame(piece.n);
    const Vec3d q0    = piece.o + plane_pt.x() * u + plane_pt.y() * v;
    double t = 0., lo = -1e9, hi = 1e9;
    for (int i = 0; i < 50; ++i) {
        const Vec3d  q  = q0 + t * piece.n;
        const double fq = field.phi(q) - level;
        if (std::abs(fq) < 1e-7)
            return q;
        (fq < 0. ? lo : hi) = t;
        const double d  = field.gradient(q).dot(piece.n);
        double       tn = d > 1e-9 ? t - fq / d : (fq < 0. ? t + 0.5 : t - 0.5);
        if (!(tn > lo && tn < hi))
            tn = (lo > -1e8 && hi < 1e8) ? 0.5 * (lo + hi) : (fq < 0. ? t + 0.5 : t - 0.5);
        t = tn;
    }
    return q0 + t * piece.n;
}

std::vector<Vec3d> lift_polyline(const Piece &piece, const Polyline &road, const LayerField &field, double level, double max_chord_err)
{
    std::vector<Vec3d> out;
    if (road.points.empty())
        return out;
    auto plane = [](const Point &p) { return Vec2d(unscaled(p.x()), unscaled(p.y())); };
    std::function<void(const Vec2d &, const Vec3d &, const Vec2d &, const Vec3d &, int)> seg =
        [&](const Vec2d &a, const Vec3d &la, const Vec2d &b, const Vec3d &lb, int depth) {
            const Vec2d m  = 0.5 * (a + b);
            const Vec3d lm = lift(piece, m, field, level);
            if (depth < 12 && (lm - 0.5 * (la + lb)).norm() > max_chord_err) {
                seg(a, la, m, lm, depth + 1);
                seg(m, lm, b, lb, depth + 1);
            } else
                out.push_back(lb);
        };
    Vec2d a  = plane(road.points.front());
    Vec3d la = lift(piece, a, field, level);
    out.push_back(la);
    constexpr double SampleStep = 1.;
    for (size_t i = 1; i < road.points.size(); ++i) {
        const Vec2d  end = plane(road.points[i]);
        const size_t n   = size_t(std::max(1., std::ceil((end - a).norm() / SampleStep)));
        const Vec2d  a0  = a;
        for (size_t j = 1; j <= n; ++j) {
            const Vec2d b  = j == n ? end : a0 + (end - a0) * (double(j) / double(n));
            const Vec3d lb = lift(piece, b, field, level);
            seg(a, la, b, lb, 0);
            a  = b;
            la = lb;
        }
    }
    return out;
}

double bead_height(const LayerField &field, const Vec3d &p, double level_below, double level, const Vec3d &axis)
{
    if (axis.z() > 1. - 1e-12) {
        const Vec2d xy = p.head<2>();
        return field.z_at(xy, level) - field.z_at(xy, level_below);
    }
    double hi = 0., lo = -0.05;
    while (field.phi(p + lo * axis) > level_below && lo > -50.)
        lo *= 2.;
    for (int i = 0; i < 50; ++i) {
        const double mid = 0.5 * (lo + hi);
        (field.phi(p + mid * axis) > level_below ? hi : lo) = mid;
    }
    return -0.5 * (lo + hi);
}

Vec3d tool_axis(const LayerField &field, const Vec3d &p, double tilt_cap)
{
    if (tilt_cap <= 0.)
        return Vec3d::UnitZ();
    static const bool given = [] { const char *v = research_switch("NP_FIELD_AXIS"); return v != nullptr && *v == '1'; }();
    const std::optional<Vec3d> axis = given ? field.given_axis(p) : std::nullopt;
    Vec3d                      g    = axis ? *axis : field.gradient(p);
    if (g.squaredNorm() < 1e-24)
        return Vec3d::UnitZ();
    g.normalize();
    const double tilt = std::acos(std::clamp(g.z(), -1., 1.));
    if (tilt <= tilt_cap)
        return g;
    Vec3d h(g.x(), g.y(), 0.);
    if (h.squaredNorm() < 1e-24)
        return Vec3d::UnitZ();
    return std::cos(tilt_cap) * Vec3d::UnitZ() + std::sin(tilt_cap) * h.normalized();
}

std::vector<Vec3f> smooth_axes(const std::vector<Vec3d> &tips, const std::vector<Vec3f> &exact, double sigma, double max_dev)
{
    const size_t        m = exact.size();
    std::vector<double> s(m, 0.);
    for (size_t i = 1; i < m; ++i)
        s[i] = s[i - 1] + (tips[i] - tips[i - 1]).norm();
    std::vector<Vec3f> out(m);
    size_t             lo = 0, hi = 0;
    for (size_t i = 0; i < m; ++i) {
        while (s[i] - s[lo] > 3. * sigma)
            ++lo;
        while (hi + 1 < m && s[hi + 1] - s[i] <= 3. * sigma)
            ++hi;
        Vec3d sum = Vec3d::Zero();
        for (size_t j = lo; j <= hi; ++j)
            sum += std::exp(-0.5 * sqr((s[j] - s[i]) / sigma)) * exact[j].cast<double>();
        const Vec3d e = exact[i].cast<double>().normalized();
        Vec3d       a = sum.squaredNorm() > 1e-24 ? Vec3d(sum.normalized()) : e;
        if (const double off = std::acos(std::clamp(a.dot(e), -1., 1.)); off > max_dev)
            a = (Eigen::Quaterniond::Identity().slerp(1. - max_dev / off, Eigen::Quaterniond::FromTwoVectors(a, e)) * a).normalized();
        out[i] = a.cast<float>();
    }
    return out;
}

std::vector<Vec3f> tube_axes(const std::vector<Vec3f> &exact, double tube, double tilt_cap, double rate_b, double rate_c)
{
    struct Pose { double tilt, azimuth; };
    const auto axis_of = [](const Pose &p) {
        return Vec3d(std::sin(p.tilt) * std::cos(p.azimuth), std::sin(p.tilt) * std::sin(p.azimuth), std::cos(p.tilt));
    };
    const auto pose_of = [](const Vec3d &a, const Pose &from) {
        const double tilt = std::acos(std::clamp(a.z(), -1., 1.));
        return Pose{ tilt, tilt < 1e-9 ? from.azimuth : from.azimuth + std::remainder(std::atan2(a.y(), a.x()) - from.azimuth, 2. * M_PI) };
    };
    const auto cost = [&](const Pose &a, const Pose &b) {
        const double dc = a.tilt < 1e-9 || b.tilt < 1e-9 ? 0. : std::abs(b.azimuth - a.azimuth);
        return std::max(std::abs(b.tilt - a.tilt) / rate_b, dc / rate_c) + 1e-4 * b.tilt / rate_b;
    };
    const double cos_tube = std::cos(tube);
    const auto step = [&](const Pose &from, const Vec3d &e) {
        if (axis_of(from).dot(e) >= cos_tube - 1e-12)
            return from;
        Pose       best = pose_of(e, from);
        double     best_cost = cost(from, best);
        const auto consider = [&](const Vec3d &a) {
            const Pose p = pose_of(a, from);
            if (p.tilt > tilt_cap + 1e-9)
                return std::numeric_limits<double>::infinity();
            const double c = cost(from, p);
            if (c < best_cost) {
                best      = p;
                best_cost = c;
            }
            return c;
        };
        if (std::acos(std::clamp(e.z(), -1., 1.)) <= tube)
            consider(Vec3d::UnitZ());
        const Vec3d u = (std::abs(e.z()) < 0.9 ? Vec3d::UnitZ() : Vec3d::UnitX()).cross(e).normalized(), v = e.cross(u);
        const auto  rim = [&](double t) { return (cos_tube * e + std::sin(tube) * (std::cos(t) * u + std::sin(t) * v)).normalized(); };
        constexpr int samples = 48;
        double        t_best = 0., c_best = std::numeric_limits<double>::infinity();
        for (int s = 0; s < samples; ++s) {
            const double t = 2. * M_PI * s / samples;
            if (const double c = consider(rim(t)); c < c_best) {
                c_best = c;
                t_best = t;
            }
        }
        for (double span = M_PI / samples; span > 1e-4; span *= 0.5)
            for (const double t : { t_best - span, t_best + span })
                if (const double c = consider(rim(t)); c < c_best) {
                    c_best = c;
                    t_best = t;
                }
        return best;
    };
    const size_t m = exact.size();
    std::vector<Vec3f> out(m);
    if (m == 0)
        return out;
    Pose p{ 0., 0. };
    p = pose_of(Vec3d(exact.back().cast<double>()), p);
    p.tilt = 0.;
    for (size_t q = m; q-- > 0;)
        p = step(p, exact[q].cast<double>().normalized());
    for (size_t i = 0; i < m; ++i) {
        p      = step(p, exact[i].cast<double>().normalized());
        out[i] = axis_of(p).cast<float>();
    }
    return out;
}

}
