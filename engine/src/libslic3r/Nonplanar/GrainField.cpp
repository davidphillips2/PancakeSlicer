#include "GrainField.hpp"

#include "HeightField.hpp"
#include "SurfaceClip.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/SLA/IndexedMesh.hpp"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace Slic3r::Nonplanar {

namespace {

constexpr double WallTilt     = 0.35;
constexpr double FlatTilt     = 0.7;
constexpr double KnotStretch  = 0.3;
constexpr double KnotSpacing  = 3.;
constexpr double KnotMargin   = 2.5;
constexpr double SmallestSize = 1.5;
constexpr double FlatFade     = 3.;
constexpr double StrataSlope  = 0.06;
constexpr double StrataDip    = 0.35;
constexpr double StrataLength = 6.;
constexpr double HeadSlack    = 0.5;
constexpr int    MaxKnots     = 600;
constexpr int    MaxMisses    = 600;

class Random
{
public:
    explicit Random(uint64_t seed) : m_state(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
    double next()
    {
        uint64_t z = (m_state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return double((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
    }

private:
    uint64_t m_state;
};

struct Knot
{
    Vec3d  at;
    double size, amplitude;
};

struct Wave
{
    Vec3d  k;
    double phase, amplitude;
};

class WallSampler
{
public:
    explicit WallSampler(const indexed_triangle_set &mesh) : m_mesh(mesh)
    {
        double sum = 0.;
        for (size_t i = 0; i < mesh.indices.size(); ++i) {
            const auto  &f = mesh.indices[i];
            const Vec3d  a = mesh.vertices[size_t(f[0])].cast<double>();
            const Vec3d  n = (mesh.vertices[size_t(f[1])].cast<double>() - a).cross(mesh.vertices[size_t(f[2])].cast<double>() - a);
            const double l = n.norm();
            if (l <= 0. || std::abs(n.z()) > WallTilt * l)
                continue;
            sum += l;
            m_faces.push_back(i);
            m_until.push_back(sum);
        }
    }
    bool  empty() const { return m_faces.empty(); }
    Vec3d draw(Random &random) const
    {
        const double pick = random.next() * m_until.back();
        const size_t i    = std::min(size_t(std::upper_bound(m_until.begin(), m_until.end(), pick) - m_until.begin()), m_faces.size() - 1);
        const auto  &f    = m_mesh.indices[m_faces[i]];
        const double s    = std::sqrt(random.next()), t = random.next();
        return (1. - s) * m_mesh.vertices[size_t(f[0])].cast<double>() + s * (1. - t) * m_mesh.vertices[size_t(f[1])].cast<double>() +
               s * t * m_mesh.vertices[size_t(f[2])].cast<double>();
    }

private:
    const indexed_triangle_set &m_mesh;
    std::vector<size_t>         m_faces;
    std::vector<double>         m_until;
};

indexed_triangle_set flat_faces(const indexed_triangle_set &mesh)
{
    indexed_triangle_set out;
    out.vertices = mesh.vertices;
    for (const auto &f : mesh.indices) {
        const Vec3f a = mesh.vertices[size_t(f[0])];
        const Vec3f n = (mesh.vertices[size_t(f[1])] - a).cross(mesh.vertices[size_t(f[2])] - a);
        if (std::abs(n.z()) > FlatTilt * n.norm())
            out.indices.push_back(f);
    }
    return out;
}

std::vector<Knot> seed_knots(const WallSampler &walls, const std::function<double(const Vec3d &)> &from_flat, Random &random, double &size,
                             double strength)
{
    double widest = 0.;
    {
        Random probe = random;
        for (int i = 0; i < 2000; ++i)
            widest = std::max(widest, from_flat(walls.draw(probe)));
    }
    size = std::min(size, 0.9 * widest / KnotMargin);
    std::vector<Knot> knots;
    if (size < SmallestSize)
        return knots;
    for (int misses = 0; misses < MaxMisses && int(knots.size()) < MaxKnots;) {
        const Vec3d  p = walls.draw(random);
        const double s = size * (0.75 + 0.25 * random.next()), a = KnotStretch * s * (0.75 + 0.25 * random.next()) * strength;
        if (from_flat(p) < KnotMargin * s ||
            std::any_of(knots.begin(), knots.end(), [&](const Knot &k) { return (k.at - p).squaredNorm() < std::pow(KnotSpacing * size, 2); })) {
            ++misses;
            continue;
        }
        misses = 0;
        knots.push_back({ p, s, a });
    }
    return knots;
}

std::vector<Wave> strata_waves(Random &random, double size, double strength)
{
    std::vector<Wave> waves;
    const double      heading = 2. * PI * random.next();
    for (const double length : { 1.7, 1., 0.62, 0.41 }) {
        const double l = StrataLength * size * length, k = 2. * PI / l, a = heading + 1.2 * (random.next() - 0.5);
        waves.push_back({ Vec3d(k * std::cos(a), k * std::sin(a), StrataDip * k * (2. * random.next() - 1.)), 2. * PI * random.next(),
                          strength * StrataSlope / k });
    }
    return waves;
}

struct Bend
{
    int                nx = 0, ny = 0, nz = 0;
    double             pitch = 1., step = 0.5, bottom = 0.;
    std::vector<float> w;

    size_t column(int x, int y) const { return (size_t(y) * nx + x) * nz; }
    double at(size_t column, double z) const
    {
        const double u = std::clamp((z - bottom) / step, 0., double(nz - 1));
        const int    i = std::min(int(u), nz - 2);
        return w[column + i] + (u - i) * (w[column + i + 1] - w[column + i]);
    }
};

}

GrainReport bend_to_grain(StackLayerField &field, const indexed_triangle_set &mesh, const GrainParams &P)
{
    GrainReport report;
    report.size = P.size;
    if (P.kind == NonplanarGrain::Off || P.strength <= 0. || mesh.indices.empty())
        return report;

    const WallSampler          walls(mesh);
    const indexed_triangle_set flats = flat_faces(mesh);
    if (walls.empty())
        return report;
    const std::unique_ptr<sla::IndexedMesh> flat_mesh = flats.indices.empty() ? nullptr : std::make_unique<sla::IndexedMesh>(flats);
    const double                            h         = field.level_spacing();
    const auto from_flat = [&](const Vec3d &p) {
        const double low = p.z() - P.base;
        return flat_mesh ? std::min(low, std::sqrt(flat_mesh->squared_distance(p)) - h) : low;
    };

    Random            random(uint64_t(P.seed) + (uint64_t(P.kind) << 32));
    std::vector<Knot> knots;
    std::vector<Wave> waves;
    double            fade = FlatFade;
    if (P.kind == NonplanarGrain::Wood) {
        knots = seed_knots(walls, from_flat, random, report.size, P.strength);
        if (knots.empty())
            return report;
        report.knots = int(knots.size());
    } else {
        waves = strata_waves(random, P.size, P.strength);
        fade  = std::max(fade, P.size);
    }

    BoundingBoxf3 box;
    for (const stl_vertex &v : mesh.vertices)
        box.merge(v.cast<double>());
    const int    nx = field.nx(), ny = field.ny(), nk = field.levels();
    const size_t N = size_t(nx) * ny;
    Bend         bend;
    bend.nx     = nx;
    bend.ny     = ny;
    bend.pitch  = field.pitch();
    bend.bottom = P.base;
    bend.step   = std::min(0.5, report.size / 12.);
    bend.nz     = std::max(2, int(std::ceil((box.max.z() - P.base) / bend.step)) + 2);
    bend.w.assign(N * bend.nz, 0.f);
    const auto node = [&](int x, int y) { return Vec2d(field.origin() + field.pitch() * Vec2d(x, y)); };
    tbb::parallel_for(tbb::blocked_range<int>(0, ny), [&](const tbb::blocked_range<int> &range) {
        for (int y = range.begin(); y < range.end(); ++y)
            for (int x = 0; x < nx; ++x) {
                const Vec2d p = node(x, y);
                for (int j = 1; j < bend.nz; ++j) {
                    const double z = bend.bottom + j * bend.step;
                    double       w = 0.;
                    for (const Knot &k : knots) {
                        const double dz = (z - k.at.z()) / k.size, r2 = (p - k.at.head<2>()).squaredNorm() / (k.size * k.size) + dz * dz;
                        if (r2 < 36.)
                            w += k.amplitude * dz * std::exp(-0.5 * r2);
                    }
                    for (const Wave &wave : waves)
                        w += wave.amplitude * std::sin(wave.k.dot(Vec3d(p.x(), p.y(), z)) + wave.phase);
                    if (std::abs(w) < 1e-5)
                        continue;
                    const double t = std::clamp(from_flat(Vec3d(p.x(), p.y(), z)) / fade, 0., 1.);
                    bend.w[bend.column(x, y) + j] = float(w * t * t * (3. - 2. * t));
                }
            }
    });

    std::vector<float> tops(N, -1e9f);
    {
        const sla::IndexedMesh rays(mesh);
        tbb::parallel_for(tbb::blocked_range<int>(0, ny), [&](const tbb::blocked_range<int> &range) {
            for (int y = range.begin(); y < range.end(); ++y)
                for (int x = 0; x < nx; ++x) {
                    const Vec2d p   = node(x, y) + Vec2d(1e-5, 0.618e-5);
                    const auto  hit = rays.query_ray_hit(Vec3d(p.x(), p.y(), box.max.z() + 1.), -Vec3d::UnitZ());
                    if (hit.is_hit())
                        tops[size_t(y) * nx + x] = float(hit.position().z());
                }
        });
        const std::vector<float> hits = tops;
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                for (int j = std::max(0, y - 1); j <= std::min(ny - 1, y + 1); ++j)
                    for (int i = std::max(0, x - 1); i <= std::min(nx - 1, x + 1); ++i)
                        tops[size_t(y) * nx + x] = std::max(tops[size_t(y) * nx + x], hits[size_t(j) * nx + i]);
    }

    const std::vector<float> plain = field.data();
    const auto plain_z = [&](size_t n, double level) {
        const double u = std::max(0., (level - P.offset) / h);
        if (u >= nk - 1)
            return P.offset + plain[size_t(nk - 1) * N + n] + (u - (nk - 1)) * h;
        const int i = int(u);
        return P.offset + plain[size_t(i) * N + n] + (u - i) * (plain[size_t(i + 1) * N + n] - plain[size_t(i) * N + n]);
    };
    const auto bent_z = [&](size_t n, double level, double scale) {
        const size_t column = n * bend.nz;
        double       z      = plain_z(n, level);
        for (int i = 0; i < 40; ++i) {
            const double next = plain_z(n, level + scale * bend.at(column, z));
            const bool   done = std::abs(next - z) < 1e-6;
            z                 = next;
            if (done)
                break;
        }
        return z;
    };
    const auto plain_slope = [&](int x, int y, double z) {
        const size_t n = size_t(y) * nx + x;
        int          lo = 0, hi = nk - 1;
        while (hi - lo > 1) {
            const int mid = (lo + hi) / 2;
            (P.offset + plain[size_t(mid) * N + n] <= z ? lo : hi) = mid;
        }
        const float *level = plain.data() + size_t(lo) * N;
        return std::hypot(level[size_t(y) * nx + std::min(nx - 1, x + 1)] - level[size_t(y) * nx + std::max(0, x - 1)],
                          level[size_t(std::min(ny - 1, y + 1)) * nx + x] - level[size_t(std::max(0, y - 1)) * nx + x]) / (2. * bend.pitch);
    };

    std::vector<double> allowed(static_cast<size_t>(ny), 1.);
    const double        stretch = 1. - 1. / P.max_ratio;
    tbb::parallel_for(tbb::blocked_range<int>(1, std::max(1, ny - 1)), [&](const tbb::blocked_range<int> &range) {
        for (int y = range.begin(); y < range.end(); ++y)
            for (int x = 1; x + 1 < nx; ++x) {
                const size_t c = bend.column(x, y);
                for (int j = 1; j + 1 < bend.nz; ++j) {
                    const double z = bend.bottom + j * bend.step;
                    if (z > tops[size_t(y) * nx + x] + h)
                        break;
                    const double wz = (bend.w[c + j] - bend.w[c + j - 1]) / bend.step;
                    const double wr = std::hypot(bend.w[bend.column(x + 1, y) + j] - bend.w[bend.column(x - 1, y) + j],
                                                 bend.w[bend.column(x, y + 1) + j] - bend.w[bend.column(x, y - 1) + j]) / (2. * bend.pitch);
                    double &s = allowed[size_t(y)];
                    if (wz > 1e-9)
                        s = std::min(s, stretch / wz);
                    if (wz < -1e-9)
                        s = std::min(s, -1. / wz);
                    if (wr > 0.002) {
                        const double cap = P.head != nullptr ? P.slope_cap : std::max(0., P.slope_cap - plain_slope(x, y, z));
                        s = std::min(s, cap / std::max(1e-9, wr + cap * wz));
                    }
                }
            }
    });
    double scale = *std::min_element(allowed.begin(), allowed.end());

    if (P.head != nullptr && scale > 0.) {
        HeadEnvelope head = *P.head;
        head.lateral_margin += P.inflation;
        const HeightField like(BoundingBoxf(field.origin(), field.origin() + field.pitch() * Vec2d(nx - 1, ny - 1)), field.pitch(), 0.f);
        const int         every = std::max(1, int(std::lround(0.4 / h)));
        const auto        clears = [&](double s) {
            if (like.nx() != nx || like.ny() != ny)
                return false;
            std::atomic<bool> clear{ true };
            tbb::parallel_for(0, nk / every + 1, [&](int i) {
                const double level = P.offset + i * every * h;
                if (!clear || level <= P.base || level > box.max.z() + h)
                    return;
                HeightField bent = like, flat = like;
                for (size_t n = 0; n < N; ++n) {
                    const double z = bent_z(n, level, s), z0 = plain_z(n, level);
                    bent.data()[n] = z <= tops[n] + 0.5 * h ? float(z) : HeightField::NoData;
                    flat.data()[n] = z0 <= tops[n] + 0.5 * h ? float(z0) : HeightField::NoData;
                }
                const HeightField safe = min_safe_tip_height(bent, head, like, true), before = min_safe_tip_height(flat, head, like, true);
                for (size_t n = 0; n < N; ++n)
                    if (!std::isnan(bent.data()[n])) {
                        const double already = std::isnan(flat.data()[n]) ? -HeadSlack * h : double(before.data()[n] - flat.data()[n]);
                        if (safe.data()[n] - bent.data()[n] > std::max(already, -HeadSlack * h)) {
                            clear = false;
                            return;
                        }
                    }
            });
            return clear.load() &&
                   (!P.clears_support || P.clears_support([&](size_t n, double level) { return bent_z(n, level, s); }, plain_z));
        };
        if (!clears(scale)) {
            double lo = 0., hi = scale;
            for (int i = 0; i < 7; ++i) {
                const double mid = 0.5 * (lo + hi);
                (clears(mid) ? lo : hi) = mid;
            }
            scale = lo;
        }
    }
    report.applied = scale;
    if (scale <= 0.)
        return report;

    std::vector<GrainReport> parts(static_cast<size_t>(ny));
    tbb::parallel_for(tbb::blocked_range<int>(0, ny), [&](const tbb::blocked_range<int> &range) {
        for (int y = range.begin(); y < range.end(); ++y)
            for (int x = 0; x < nx; ++x) {
                const size_t n    = size_t(y) * nx + x;
                GrainReport &part = parts[size_t(y)];
                double       prev = P.offset + plain[n];
                for (int k = 1; k < nk; ++k) {
                    const double level = P.offset + k * h, flat = P.offset + plain[size_t(k) * N + n];
                    double       z     = flat;
                    if (level > P.base)
                        z = std::clamp(bent_z(n, level, scale), prev + 0.25 * h, prev + P.max_ratio * h);
                    field.data()[size_t(k) * N + n] = float(z - P.offset);
                    if (level > P.base && z <= tops[n]) {
                        part.max_shift = std::max(part.max_shift, std::abs(z - flat));
                        part.min_ratio = std::min(part.min_ratio, (z - prev) / h);
                        part.max_ratio = std::max(part.max_ratio, (z - prev) / h);
                    }
                    prev = z;
                }
            }
    });
    for (int y = 1; y + 1 < ny; ++y)
        for (int x = 1; x + 1 < nx; ++x)
            for (int k = 1; k < nk; ++k) {
                const float *z = field.data().data() + size_t(k) * N + size_t(y) * nx + x;
                if (*z + P.offset > tops[size_t(y) * nx + x])
                    break;
                report.max_slope = std::max(report.max_slope, double(std::hypot(z[1] - z[-1], z[nx] - z[-nx])) / (2. * bend.pitch));
            }
    for (const GrainReport &part : parts) {
        report.max_shift = std::max(report.max_shift, part.max_shift);
        report.min_ratio = std::min(report.min_ratio, part.min_ratio);
        report.max_ratio = std::max(report.max_ratio, part.max_ratio);
    }
    return report;
}

}
