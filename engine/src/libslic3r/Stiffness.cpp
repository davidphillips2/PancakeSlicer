#include "Stiffness.hpp"

#include "BoundingBox.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntity.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Layer.hpp"
#include "Nonplanar/ConformalShells.hpp"
#include "Print.hpp"
#include "libslic3r.h"

#include <Eigen/Dense>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <vector>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#include <tbb/parallel_reduce.h>

namespace Slic3r {

namespace {

constexpr double Poisson   = 0.35;
constexpr double LeastFill = 0.05;

using Mat6 = std::array<double, 36>;
using Ke = std::array<double, 576>;
using Values = std::vector<double>;

template<class F> void par(size_t n, size_t grain, F f)
{
    tbb::parallel_for(tbb::blocked_range<size_t>(0, n, grain), [&](const tbb::blocked_range<size_t> &r) { for (size_t i = r.begin(); i < r.end(); ++i) f(i); });
}
double dot(const Values &a, const Values &b)
{
    return tbb::parallel_reduce(tbb::blocked_range<size_t>(0, a.size(), 20000), 0., [&](const tbb::blocked_range<size_t> &r, double s) { for (size_t i = r.begin(); i < r.end(); ++i) s += a[i] * b[i]; return s; }, std::plus<double>());
}

Mat6 isotropic()
{
    Mat6 C{};
    const double k = 1. / ((1 + Poisson) * (1 - 2 * Poisson));
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) C[i * 6 + j] = k * (i == j ? 1 - Poisson : Poisson);
    for (int i = 3; i < 6; ++i) C[i * 7] = k * (1 - 2 * Poisson) / 2;
    return C;
}

Mat6 membrane(double c, double s)
{
    const double n = 1. / (1 - Poisson * Poisson), g = 1. / (2 * (1 + Poisson));
    const double tt[6] = {c * c, s * s, 0, 0, 0, c * s}, zz[6] = {0, 0, 1, 0, 0, 0}, tz[6] = {0, 0, 0, s, c, 0};
    Mat6 C{};
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 6; ++j) C[i * 6 + j] = n * (tt[i] * tt[j] + zz[i] * zz[j] + Poisson * (tt[i] * zz[j] + zz[i] * tt[j])) + g * tz[i] * tz[j];
    return C;
}

void b_matrix(double x, double y, double z, double h, double (&B)[6][24])
{
    for (auto &r : B) std::fill(r, r + 24, 0.);
    for (int c = 0; c < 8; ++c) {
        const double sx = (c & 1) ? 1 : -1, sy = (c & 2) ? 1 : -1, sz = (c & 4) ? 1 : -1;
        const double dx = sx * (1 + sy * y) * (1 + sz * z) / (4 * h), dy = sy * (1 + sx * x) * (1 + sz * z) / (4 * h), dz = sz * (1 + sx * x) * (1 + sy * y) / (4 * h);
        const int i = 3 * c;
        B[0][i] = dx; B[1][i + 1] = dy; B[2][i + 2] = dz;
        B[3][i + 1] = dz; B[3][i + 2] = dy; B[4][i] = dz; B[4][i + 2] = dx; B[5][i] = dy; B[5][i + 1] = dx;
    }
}

struct Cells {
    int nx = 0, ny = 0, nz = 0, s = 2;
    double h = 1;
    std::vector<float> solid;
    std::vector<int> sparse_id;
    std::vector<Mat6> sparse;
    size_t n() const { return size_t(nx) * ny * nz; }
    size_t at(int x, int y, int z) const { return (size_t(z) * ny + y) * nx + x; }
    const float *sub(size_t c) const { return solid.data() + c * s * s * s; }
};

struct Level {
    int nx, ny, nz;
    std::vector<int> cell_xyz;
    std::vector<int> node_at;
    std::vector<int> node_xyz;
    std::vector<std::array<int, 27>> nb;
    std::vector<double> A;
    std::vector<double> D;
    std::array<std::vector<int>, 8> color;
    mutable Values r;
    size_t nodes() const { return nb.size(); }
    size_t slot(int x_, int y_, int z_) const { return (size_t(z_) * (ny + 1) + y_) * (nx + 1) + x_; }
};

void setup_level(Level &L, int nx, int ny, int nz, std::vector<int> cells)
{
    L.nx = nx; L.ny = ny; L.nz = nz; L.cell_xyz = std::move(cells);
    L.node_at.assign(size_t(nx + 1) * (ny + 1) * (nz + 1), -1);
    for (size_t i = 0; i < L.cell_xyz.size(); i += 3)
        for (int c = 0; c < 8; ++c) L.node_at[L.slot(L.cell_xyz[i] + (c & 1), L.cell_xyz[i + 1] + ((c >> 1) & 1), L.cell_xyz[i + 2] + (c >> 2))] = 0;
    int n = 0;
    for (int z = 0; z <= nz; ++z)
        for (int y = 0; y <= ny; ++y)
            for (int x = 0; x <= nx; ++x)
                if (int &v = L.node_at[L.slot(x, y, z)]; v == 0) {
                    v = n++; L.node_xyz.insert(L.node_xyz.end(), {x, y, z}); L.color[(x & 1) + 2 * (y & 1) + 4 * (z & 1)].push_back(v);
                }
    L.nb.resize(n);
    par(n, 1000, [&](size_t i) {
        const int *p = &L.node_xyz[3 * i];
        for (int k = 0; k < 27; ++k) {
            const int x = p[0] + k % 3 - 1, y = p[1] + k / 3 % 3 - 1, z = p[2] + k / 9 - 1;
            L.nb[i][k] = x < 0 || y < 0 || z < 0 || x > nx || y > ny || z > nz ? -1 : L.node_at[L.slot(x, y, z)];
        }
    });
    L.A.assign(size_t(n) * 243, 0.); L.D.assign(size_t(n) * 9, 0.); L.r.assign(3 * n, 0.);
}

void add_element(Level &L, size_t e, const Ke &K)
{
    const int *p = &L.cell_xyz[3 * e];
    int id[8];
    for (int c = 0; c < 8; ++c) id[c] = L.node_at[L.slot(p[0] + (c & 1), p[1] + ((c >> 1) & 1), p[2] + (c >> 2))];
    for (int a = 0; a < 8; ++a)
        for (int b = 0; b < 8; ++b) {
            const int k = (b & 1) - (a & 1) + 1 + 3 * (((b >> 1) & 1) - ((a >> 1) & 1) + 1) + 9 * ((b >> 2) - (a >> 2) + 1);
            double *m = &L.A[size_t(id[a]) * 243 + 9 * k];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) m[3 * i + j] += K[(3 * a + i) * 24 + 3 * b + j];
        }
}

void invert_diagonals(Level &L)
{
    par(L.nodes(), 1000, [&](size_t n) {
        const double *a = &L.A[n * 243 + 9 * 13]; double *d = &L.D[9 * n];
        const double t = 1e-9 * (a[0] + a[4] + a[8]) + 1e-300, m[9] = {a[0] + t, a[1], a[2], a[3], a[4] + t, a[5], a[6], a[7], a[8] + t};
        const double c0 = m[4] * m[8] - m[5] * m[7], c1 = m[5] * m[6] - m[3] * m[8], c2 = m[3] * m[7] - m[4] * m[6], q = 1. / (m[0] * c0 + m[1] * c1 + m[2] * c2);
        const double v[9] = {c0, m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4], c1, m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5], c2, m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
        for (int i = 0; i < 9; ++i) d[i] = v[i] * q;
    });
}

void row(const Level &L, const Values &x, size_t n, double (&o)[3])
{
    o[0] = o[1] = o[2] = 0;
    const double *a = &L.A[n * 243];
    for (int k = 0; k < 27; ++k, a += 9)
        if (const int j = L.nb[n][k]; j >= 0) {
            const double *v = &x[3 * size_t(j)];
            o[0] += a[0] * v[0] + a[1] * v[1] + a[2] * v[2];
            o[1] += a[3] * v[0] + a[4] * v[1] + a[5] * v[2];
            o[2] += a[6] * v[0] + a[7] * v[1] + a[8] * v[2];
        }
}

void apply(const Level &L, const Values &x, Values &out)
{
    par(L.nodes(), 2000, [&](size_t n) { double o[3]; row(L, x, n, o); for (int i = 0; i < 3; ++i) out[3 * n + i] = o[i]; });
}

void sweep(const Level &L, const Values &b, Values &x, bool back)
{
    for (int q = 0; q < 8; ++q) {
        const std::vector<int> &c = L.color[back ? 7 - q : q];
        par(c.size(), 500, [&](size_t i) {
            const size_t n = c[i]; double o[3]; row(L, x, n, o);
            const double r[3] = {b[3 * n] - o[0], b[3 * n + 1] - o[1], b[3 * n + 2] - o[2]}, *d = &L.D[9 * n];
            for (int k = 0; k < 3; ++k) x[3 * n + k] += d[3 * k] * r[0] + d[3 * k + 1] * r[1] + d[3 * k + 2] * r[2];
        });
    }
}

struct Solver {
    std::vector<Level> levels;
    std::vector<double> chol;
    int coarse = 0;
    std::vector<Values> rigid;

    void cycle(size_t l, const Values &b, Values &x) const
    {
        const Level &L = levels[l];
        std::fill(x.begin(), x.end(), 0.);
        if (l + 1 == levels.size()) {
            std::vector<double> y(b);
            for (int i = 0; i < coarse; ++i) { double s = y[i]; for (int j = 0; j < i; ++j) s -= chol[size_t(i) * coarse + j] * y[j]; y[i] = s / chol[size_t(i) * coarse + i]; }
            for (int i = coarse - 1; i >= 0; --i) { double s = y[i]; for (int j = i + 1; j < coarse; ++j) s -= chol[size_t(j) * coarse + i] * y[j]; y[i] = s / chol[size_t(i) * coarse + i]; }
            x = y; return;
        }
        sweep(L, b, x, false);
        const Level &C = levels[l + 1];
        Values &r = L.r; apply(L, x, r);
        Values cb(3 * C.nodes(), 0.), cx(3 * C.nodes(), 0.);
        for (size_t n = 0; n < L.nodes(); ++n) each_parent(L, C, n, [&](size_t p, double w) { for (int i = 0; i < 3; ++i) cb[3 * p + i] += w * (b[3 * n + i] - r[3 * n + i]); });
        cycle(l + 1, cb, cx);
        par(L.nodes(), 2000, [&](size_t n) { each_parent(L, C, n, [&](size_t p, double w) { for (int i = 0; i < 3; ++i) x[3 * n + i] += w * cx[3 * p + i]; }); });
        sweep(L, b, x, true);
    }
    template<class F> static void each_parent(const Level &L, const Level &C, size_t n, F f)
    {
        const int *p = &L.node_xyz[3 * n];
        for (int dz = 0; dz <= (p[2] & 1); ++dz)
            for (int dy = 0; dy <= (p[1] & 1); ++dy)
                for (int dx = 0; dx <= (p[0] & 1); ++dx)
                    f(size_t(C.node_at[C.slot(p[0] / 2 + dx, p[1] / 2 + dy, p[2] / 2 + dz)]), ((p[0] & 1) ? .5 : 1) * ((p[1] & 1) ? .5 : 1) * ((p[2] & 1) ? .5 : 1));
    }
    void free_of_rigid(Values &v) const
    {
        for (const Values &q : rigid) { const double a = dot(q, v); par(v.size(), 20000, [&](size_t i) { v[i] -= a * q[i]; }); }
    }
    int solve(const Values &b, Values &x, double tol, int most) const
    {
        const Level &L = levels[0];
        const size_t n = b.size();
        Values r(n), z(n), p(n), q(n);
        apply(L, x, q);
        for (size_t i = 0; i < n; ++i) r[i] = b[i] - q[i];
        free_of_rigid(r);
        const double stop = tol * std::sqrt(dot(b, b));
        double rz = 0;
        int it = 0;
        for (; it < most && std::sqrt(dot(r, r)) > stop; ++it) {
            cycle(0, r, z); free_of_rigid(z);
            const double now = dot(r, z), beta = it ? now / rz : 0; rz = now;
            par(n, 20000, [&](size_t i) { p[i] = z[i] + beta * p[i]; });
            apply(L, p, q);
            const double a = rz / dot(p, q);
            par(n, 20000, [&](size_t i) { x[i] += a * p[i]; r[i] -= a * q[i]; });
        }
        free_of_rigid(x);
        return it;
    }
};

std::vector<int> largest_piece(const Cells &g)
{
    const int n3 = g.s * g.s * g.s;
    std::vector<uint8_t> on(g.n());
    par(g.n(), 1000, [&](size_t c) {
        double f = 0; for (int i = 0; i < n3; ++i) f += g.sub(c)[i];
        f /= n3; if (!g.sparse_id.empty() && g.sparse_id[c] >= 0) { const Mat6 &m = g.sparse[g.sparse_id[c]]; f += m[14]; }
        on[c] = f > LeastFill;
    });
    std::vector<int> best, now;
    for (size_t s = 0; s < g.n(); ++s) {
        if (on[s] != 1) continue;
        now.assign(1, int(s)); on[s] = 2;
        for (size_t i = 0; i < now.size(); ++i) {
            const int c = now[i], x = c % g.nx, y = c / g.nx % g.ny, z = c / g.nx / g.ny;
            const int step[6] = {x > 0 ? c - 1 : -1, x + 1 < g.nx ? c + 1 : -1, y > 0 ? c - g.nx : -1, y + 1 < g.ny ? c + g.nx : -1, z > 0 ? c - g.nx * g.ny : -1, z + 1 < g.nz ? c + g.nx * g.ny : -1};
            for (int t : step) if (t >= 0 && on[t] == 1) { on[t] = 2; now.push_back(t); }
        }
        if (now.size() > best.size()) best.swap(now);
    }
    std::sort(best.begin(), best.end());
    std::vector<int> out;
    for (int c : best) out.insert(out.end(), {c % g.nx, c / g.nx % g.ny, c / g.nx / g.ny});
    return out;
}

std::vector<Values> rigid_modes(const Level &L)
{
    std::vector<Values> rigid;
    double mid[3] = {};
    for (size_t i = 0; i < L.nodes(); ++i) for (int d = 0; d < 3; ++d) mid[d] += L.node_xyz[3 * i + d] / double(L.nodes());
    for (int k = 0; k < 6; ++k) {
        Values v(3 * L.nodes(), 0.);
        for (size_t i = 0; i < L.nodes(); ++i) {
            const double x[3] = {L.node_xyz[3 * i] - mid[0], L.node_xyz[3 * i + 1] - mid[1], L.node_xyz[3 * i + 2] - mid[2]};
            if (k < 3) v[3 * i + k] = 1; else { const int a = (k + 1) % 3, b = (k + 2) % 3; v[3 * i + a] = -x[b]; v[3 * i + b] = x[a]; }
        }
        for (const Values &q : rigid) { const double a = dot(q, v); for (size_t i = 0; i < v.size(); ++i) v[i] -= a * q[i]; }
        const double len = std::sqrt(dot(v, v)); for (double &t : v) t /= len;
        rigid.push_back(std::move(v));
    }
    return rigid;
}

Solver build(const Cells &g)
{
    const Mat6 iso = isotropic();
    const int s = g.s, n3 = s * s * s;
    auto stiffness = [&](const Mat6 &C, double x, double y, double z, double vol, Ke &K) {
        double B[6][24], CB[6][24]; b_matrix(x, y, z, g.h, B);
        for (int i = 0; i < 6; ++i) for (int j = 0; j < 24; ++j) { double v = 0; for (int k = 0; k < 6; ++k) v += C[i * 6 + k] * B[k][j]; CB[i][j] = v; }
        for (int i = 0; i < 24; ++i) for (int j = 0; j < 24; ++j) { double v = 0; for (int k = 0; k < 6; ++k) v += B[k][i] * CB[k][j]; K[i * 24 + j] += vol * v; }
    };
    struct Piece { Ke K{}; double Bm[6][24] = {}, Gm[6][9] = {}, Kua[24][9] = {}, Kaa[9][9] = {}, vol = 0; };
    std::vector<Piece> part(n3);
    for (int i = 0; i < n3; ++i) {
        auto at = [&](int k) { return (2. * k + 1) / s - 1; };
        const double o = 1. / s / std::sqrt(3.), w = std::pow(g.h / s / 2, 3);
        Piece &P = part[i];
        for (int q = 0; q < 8; ++q) {
            const double x[3] = {at(i % s) + ((q & 1) ? o : -o), at(i / s % s) + ((q & 2) ? o : -o), at(i / s / s) + ((q & 4) ? o : -o)};
            stiffness(iso, x[0], x[1], x[2], w, P.K);
            double B[6][24], G[6][9] = {}, CG[6][9]; b_matrix(x[0], x[1], x[2], g.h, B);
            for (int d = 0; d < 3; ++d) {
                double e[3] = {}; e[d] = -4 * x[d] / g.h; const int c = 3 * d;
                G[0][c] = e[0]; G[1][c + 1] = e[1]; G[2][c + 2] = e[2]; G[3][c + 1] = e[2]; G[3][c + 2] = e[1]; G[4][c] = e[2]; G[4][c + 2] = e[0]; G[5][c] = e[1]; G[5][c + 1] = e[0];
            }
            for (int a = 0; a < 6; ++a) for (int b = 0; b < 9; ++b) { CG[a][b] = 0; for (int k = 0; k < 6; ++k) CG[a][b] += iso[a * 6 + k] * G[k][b]; }
            for (int k = 0; k < 6; ++k) { for (int a = 0; a < 24; ++a) P.Bm[k][a] += w * B[k][a]; for (int b = 0; b < 9; ++b) P.Gm[k][b] += w * G[k][b]; }
            for (int b = 0; b < 9; ++b) for (int k = 0; k < 6; ++k) { for (int a = 0; a < 24; ++a) P.Kua[a][b] += w * B[k][a] * CG[k][b]; for (int a = 0; a < 9; ++a) P.Kaa[a][b] += w * G[k][a] * CG[k][b]; }
            P.vol += w;
        }
    }
    auto relax = [&](const float *f, Ke &K) {
        double Bm[6][24] = {}, Gm[6][9] = {}, M[9][33] = {}, vol = 0;
        for (int i = 0; i < n3; ++i) if (f[i] > 0) {
            const Piece &P = part[i]; vol += f[i] * P.vol;
            for (int k = 0; k < 6; ++k) { for (int a = 0; a < 24; ++a) Bm[k][a] += f[i] * P.Bm[k][a]; for (int b = 0; b < 9; ++b) Gm[k][b] += f[i] * P.Gm[k][b]; }
            for (int b = 0; b < 9; ++b) { for (int a = 0; a < 9; ++a) M[b][a] += f[i] * P.Kaa[b][a]; for (int a = 0; a < 24; ++a) M[b][9 + a] += f[i] * P.Kua[a][b]; }
        }
        if (vol <= 0) return;
        double CG[6][9]; for (int a = 0; a < 6; ++a) for (int b = 0; b < 9; ++b) { CG[a][b] = 0; for (int k = 0; k < 6; ++k) CG[a][b] += iso[a * 6 + k] * Gm[k][b] / vol; }
        for (int b = 0; b < 9; ++b) for (int k = 0; k < 6; ++k) { for (int a = 0; a < 9; ++a) M[b][a] -= Gm[k][a] * CG[k][b]; for (int a = 0; a < 24; ++a) M[b][9 + a] -= Bm[k][a] * CG[k][b]; }
        double R[9][24]; for (int b = 0; b < 9; ++b) for (int a = 0; a < 24; ++a) R[b][a] = M[b][9 + a];
        const double t = vol / g.h / g.h * 1e-2; for (int b = 0; b < 9; ++b) M[b][b] += t;
        for (int i = 0; i < 9; ++i) { const double d = 1 / M[i][i]; for (int j = i; j < 33; ++j) M[i][j] *= d; for (int k = 0; k < 9; ++k) if (k != i) if (const double q = M[k][i]; q != 0) for (int j = i; j < 33; ++j) M[k][j] -= q * M[i][j]; }
        for (int i = 0; i < 24; ++i) for (int b = 0; b < 9; ++b) for (int j = 0; j < 24; ++j) K[i * 24 + j] -= R[b][i] * M[b][9 + j];
    };
    Solver S;
    std::vector<int> cells = largest_piece(g);
    std::vector<Ke> kept;
    int nx = g.nx, ny = g.ny, nz = g.nz;
    for (int l = 0;; ++l) {
        S.levels.emplace_back(); Level &L = S.levels.back();
        setup_level(L, nx, ny, nz, std::move(cells));
        const size_t ne = L.cell_xyz.size() / 3;
        const bool last = L.nodes() <= 250;
        const int cx = (nx + 1) / 2, cy = (ny + 1) / 2, cz = (nz + 1) / 2;
        std::vector<int> parent(size_t(cx) * cy * cz, -1); std::vector<Ke> next;
        cells.clear();
        if (!last) for (size_t e = 0; e < ne; ++e) {
            const int *p = &L.cell_xyz[3 * e]; int &q = parent[(size_t(p[2] / 2) * cy + p[1] / 2) * cx + p[0] / 2];
            if (q < 0) { q = int(cells.size() / 3); cells.insert(cells.end(), {p[0] / 2, p[1] / 2, p[2] / 2}); }
        }
        next.assign(cells.size() / 3, Ke{});
        std::array<std::vector<int>, 64> color;
        for (size_t e = 0; e < ne; ++e) { const int *p = &L.cell_xyz[3 * e]; color[(p[0] & 3) + 4 * (p[1] & 3) + 16 * (p[2] & 3)].push_back(int(e)); }
        std::array<std::vector<int>, 8> group;
        for (int c = 0; c < 64; ++c) { const int x = c & 3, y = (c >> 2) & 3, z = c >> 4; auto &t = group[(x >> 1) + 2 * (y >> 1) + 4 * (z >> 1)]; t.insert(t.end(), color[c].begin(), color[c].end()); }
        double T[8][8][8];
        for (int o = 0; o < 8; ++o) for (int a = 0; a < 8; ++a) for (int b = 0; b < 8; ++b) {
            double w = 1; for (int d = 0; d < 3; ++d) { const double at = (((o >> d) & 1) + ((a >> d) & 1)) / 2.; w *= ((b >> d) & 1) ? at : 1 - at; } T[o][a][b] = w;
        }
        for (auto &grp : group) {
            std::sort(grp.begin(), grp.end(), [&](int a, int b) { auto key = [&](int e) { const int *p = &L.cell_xyz[3 * e]; return (size_t(p[2] / 2) * cy + p[1] / 2) * cx + p[0] / 2; }; return key(a) < key(b); });
            std::vector<size_t> block{0};
            for (size_t i = 1; i <= grp.size(); ++i) {
                auto key = [&](int e) { const int *p = &L.cell_xyz[3 * e]; return (size_t(p[2] / 2) * cy + p[1] / 2) * cx + p[0] / 2; };
                if (i == grp.size() || key(grp[i]) != key(grp[i - 1])) block.push_back(i);
            }
            if (grp.empty()) continue;
            par(block.size() - 1, 32, [&](size_t bi) {
                for (size_t i = block[bi]; i < block[bi + 1]; ++i) {
                    const int e = grp[i], *p = &L.cell_xyz[3 * e];
                    Ke K{};
                    if (l == 0) {
                        const size_t c = g.at(p[0], p[1], p[2]); const float *f = g.sub(c); double mean = 0;
                        for (int k = 0; k < n3; ++k) if (f[k] > 0) { mean += f[k]; for (int j = 0; j < 576; ++j) K[j] += f[k] * part[k].K[j]; }
                        if (mean > 0) relax(f, K);
                        if (!g.sparse_id.empty() && g.sparse_id[c] >= 0) for (int q = 0; q < 8; ++q) { const double t = 1 / std::sqrt(3.); stiffness(g.sparse[g.sparse_id[c]], (q & 1) ? t : -t, (q & 2) ? t : -t, (q & 4) ? t : -t, std::pow(g.h / 2, 3), K); }
                    } else K = kept[e];
                    add_element(L, e, K);
                    if (last) continue;
                    const int o = (p[0] & 1) + 2 * (p[1] & 1) + 4 * (p[2] & 1);
                    Ke &C = next[parent[(size_t(p[2] / 2) * cy + p[1] / 2) * cx + p[0] / 2]];
                    Ke KT{};
                    for (int i1 = 0; i1 < 24; ++i1) for (int a = 0; a < 8; ++a) for (int b = 0; b < 8; ++b) if (const double w = T[o][a][b]; w != 0) for (int d = 0; d < 3; ++d) KT[i1 * 24 + 3 * b + d] += w * K[i1 * 24 + 3 * a + d];
                    for (int a = 0; a < 8; ++a) for (int b = 0; b < 8; ++b) if (const double w = T[o][a][b]; w != 0) for (int d = 0; d < 3; ++d) for (int j = 0; j < 24; ++j) C[(3 * b + d) * 24 + j] += w * KT[(3 * a + d) * 24 + j];
                }
            });
        }
        invert_diagonals(L);
        kept = std::move(next);
        if (last) break;
        nx = cx; ny = cy; nz = cz;
    }
    const Level &C = S.levels.back();
    const int n = S.coarse = int(3 * C.nodes());
    S.chol.assign(size_t(n) * n, 0.);
    double trace = 0;
    for (size_t i = 0; i < C.nodes(); ++i) for (int k = 0; k < 27; ++k) if (int j = C.nb[i][k]; j >= 0) for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b) S.chol[(3 * i + a) * n + 3 * j + b] = C.A[i * 243 + 9 * k + 3 * a + b];
    for (int i = 0; i < n; ++i) trace += S.chol[size_t(i) * n + i];
    for (int i = 0; i < n; ++i) S.chol[size_t(i) * n + i] += 1e-8 * trace / n;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j <= i; ++j) {
            double v = S.chol[size_t(i) * n + j]; for (int k = 0; k < j; ++k) v -= S.chol[size_t(i) * n + k] * S.chol[size_t(j) * n + k];
            S.chol[size_t(i) * n + j] = i == j ? std::sqrt(std::max(v, 1e-12 * trace / n)) : v / S.chol[size_t(j) * n + j];
        }
    S.rigid = rigid_modes(S.levels[0]);
    return S;
}


struct Bead { Vec2d a, b; double top, height, width; bool sparse; };

void collect(const ExtrusionEntity &entity, double z, double floor, const Vec2d &origin, std::vector<Bead> &out)
{
    auto add = [&](const ExtrusionPath &path) {
        if (path.is_force_no_extrusion() || path.width <= 0 || path.height <= 0) return;
        const double height = is_bridge(path.role()) ? path.mm3_per_mm / path.width : path.height;
        const double from = path.nonplanar_source ? -floor : z;
        const Points3 &p = path.polyline.points;
        for (size_t i = 1; i < p.size(); ++i)
            out.push_back({ unscale(p[i - 1].to_point()) - origin, unscale(p[i].to_point()) - origin, from + unscale<double>(p[i - 1].z() + p[i].z()) / 2, height, path.width, path.role() == erInternalInfill });
    };
    if (const auto *path = dynamic_cast<const ExtrusionPath *>(&entity)) add(*path);
    else if (const auto *loop = dynamic_cast<const ExtrusionLoop *>(&entity)) { for (const ExtrusionPath &p : loop->paths) add(p); for (const ExtrusionPath &p : loop->raised) add(p); }
    else if (const auto *multi = dynamic_cast<const ExtrusionMultiPath *>(&entity)) for (const ExtrusionPath &p : multi->paths) add(p);
    else if (const auto *all = dynamic_cast<const ExtrusionEntityCollection *>(&entity)) for (const ExtrusionEntity *e : all->entities) collect(*e, z, floor, origin, out);
}

struct Slab { double bottom, top; const Layer *layer = nullptr; std::vector<const Bead *> beads; };

void fill_slabs(Cells &g, const std::vector<Slab> &slabs, const std::function<void()> &check, const std::function<void(const Slab &, std::vector<float> &)> &cover)
{
    const double sub = g.h / g.s;
    const int    X = g.nx * g.s, Y = g.ny * g.s;
    par(g.nz, 1, [&](size_t cz) {
        check();
        std::vector<float> share;
        for (const Slab &slab : slabs) {
            if (slab.top <= cz * g.h || slab.bottom >= (cz + 1) * g.h) continue;
            share.assign(size_t(X) * Y, 0.f);
            cover(slab, share);
            for (int k = 0; k < g.s; ++k) {
                const double low = cz * g.h + k * sub, part = (std::min(slab.top, low + sub) - std::max(slab.bottom, low)) / sub;
                if (part <= 0) continue;
                for (int y = 0; y < Y; ++y)
                    for (int x = 0; x < X; ++x)
                        if (const float f = share[size_t(y) * X + x]; f > 0) {
                            float &v = g.solid[g.at(x / g.s, y / g.s, int(cz)) * g.s * g.s * g.s + (k * g.s + y % g.s) * g.s + x % g.s];
                            v = std::min(1.f, float(v + part * f));
                        }
            }
        }
    });
}

void cover_outline(const Cells &g, const ExPolygons &outline, const Vec2d &origin, std::vector<float> &share)
{
    const double sub = g.h / g.s;
    const int    X = g.nx * g.s, Y = g.ny * g.s, rows = 3;
    std::vector<std::vector<double>> cuts(size_t(Y) * rows);
    for (const ExPolygon &island : outline)
        for (const Line &line : island.lines()) {
            Vec2d a = (unscale(line.a) - origin) / sub, b = (unscale(line.b) - origin) / sub;
            if (a.y() > b.y()) std::swap(a, b);
            for (int r = std::max(0, int(std::ceil(a.y() * rows - .5))); r < Y * rows && (r + .5) / rows < b.y(); ++r)
                cuts[r].push_back(a.x() + (b.x() - a.x()) * ((r + .5) / rows - a.y()) / (b.y() - a.y()));
        }
    for (int r = 0; r < Y * rows; ++r) {
        std::sort(cuts[r].begin(), cuts[r].end());
        for (size_t i = 0; i + 1 < cuts[r].size(); i += 2) {
            const double from = std::max(0., cuts[r][i]), to = std::min(double(X), cuts[r][i + 1]);
            for (int x = int(from); x < X && x < to; ++x) share[size_t(r / rows) * X + x] += float((std::min(to, x + 1.) - std::max(from, double(x))) / rows);
        }
    }
}

void cover_beads(const Cells &g, const std::vector<const Bead *> &beads, std::vector<float> &share)
{
    const double sub = g.h / g.s;
    const int    X = g.nx * g.s, Y = g.ny * g.s, q = std::max(1, int(std::ceil(sub / 0.13)));
    const double d = sub / q;
    std::vector<uint8_t> mask(size_t(X) * q * Y * q, 0);
    for (const Bead *b : beads) {
        if (b->sparse) continue;
        const double r = b->width / 2;
        const Vec2d  along = b->b - b->a, low = b->a.cwiseMin(b->b), high = b->a.cwiseMax(b->b);
        const double len2 = along.squaredNorm();
        for (int y = std::max(0, int((low.y() - r) / d)); y <= std::min(Y * q - 1, int((high.y() + r) / d)); ++y)
            for (int x = std::max(0, int((low.x() - r) / d)); x <= std::min(X * q - 1, int((high.x() + r) / d)); ++x) {
                const Vec2d  p = Vec2d((x + .5) * d, (y + .5) * d) - b->a;
                const double t = len2 > 0 ? std::clamp(p.dot(along) / len2, 0., 1.) : 0.;
                if ((p - t * along).squaredNorm() <= r * r) mask[size_t(y) * X * q + x] = 1;
            }
    }
    for (int y = 0; y < Y * q; ++y)
        for (int x = 0; x < X * q; ++x)
            if (mask[size_t(y) * X * q + x]) share[size_t(y / q) * X + x / q] += float(1. / (q * q));
}

void add_sparse(Cells &g, const std::vector<Bead> &beads)
{
    g.sparse_id.assign(g.n(), -1);
    const Mat6 iso = isotropic();
    for (const Bead &b : beads) {
        const Vec2d  along = b.b - b.a;
        const double len = along.norm(), bottom = std::max(0., b.top - b.height);
        if (!b.sparse || len < 1e-6) continue;
        Mat6         M = membrane(along.x() / len, along.y() / len);
        const double e = std::min(1., b.width * b.width / (g.h * g.h));
        for (int k = 0; k < 36; ++k) M[k] = (1 - e) * M[k] + e * iso[k];
        const int n = std::max(1, int(std::ceil(len / (g.h / 2))));
        for (int i = 0; i < n; ++i) {
            const Vec2d p = (b.a + along * ((i + .5) / n)) / g.h;
            const int   x = int(p.x()), y = int(p.y());
            if (p.x() < 0 || p.y() < 0 || x >= g.nx || y >= g.ny) continue;
            for (int z = int(bottom / g.h + 1e-6); z < g.nz && z * g.h < b.top - 1e-6; ++z) {
                const double v = len / n * b.width * (std::min(b.top, (z + 1) * g.h) - std::max(bottom, z * g.h)) / (g.h * g.h * g.h);
                if (v <= 0) continue;
                int &id = g.sparse_id[g.at(x, y, z)];
                if (id < 0) { id = int(g.sparse.size()); g.sparse.push_back(Mat6{}); }
                for (int k = 0; k < 36; ++k) g.sparse[id][k] += v * M[k];
            }
        }
    }
}

Values skin_of(const Cells &g, const Level &L)
{
    std::vector<uint8_t> on(g.n(), 0);
    for (size_t e = 0; e < L.cell_xyz.size(); e += 3) on[g.at(L.cell_xyz[e], L.cell_xyz[e + 1], L.cell_xyz[e + 2])] = 1;
    Values    skin(3 * L.nodes(), 0.);
    double total = 0;
    for (size_t e = 0; e < L.cell_xyz.size(); e += 3) {
        const int *at = &L.cell_xyz[e];
        const float *f = g.sub(g.at(at[0], at[1], at[2]));
        const double fill = std::accumulate(f, f + g.s * g.s * g.s, 0.);
        for (int d = 0; d < 3; ++d)
            for (int side = 0; side < 2; ++side) {
                int p[3] = { at[0], at[1], at[2] };
                const int m[3] = { g.nx, g.ny, g.nz };
                p[d] += side ? 1 : -1;
                if (p[d] >= 0 && p[d] < m[d] && on[g.at(p[0], p[1], p[2])]) continue;
                for (int c = 0; c < 8; ++c)
                    if (((c >> d) & 1) == side) {
                        const int n = L.node_at[L.slot(at[0] + (c & 1), at[1] + ((c >> 1) & 1), at[2] + (c >> 2))];
                        for (int k = 0; k < 3; ++k) skin[3 * n + k] += fill;
                        total += fill;
                    }
            }
    }
    for (double &v : skin) v /= total;
    return skin;
}

std::vector<Values> holds_and_pushes(const Level &L, const Values &skin, double h, int count)
{
    std::vector<int> outside;
    std::vector<Vec3d> at(L.nodes());
    BoundingBoxf3 box;
    for (size_t n = 0; n < L.nodes(); ++n) {
        at[n] = h * Vec3d(L.node_xyz[3 * n], L.node_xyz[3 * n + 1], L.node_xyz[3 * n + 2]);
        if (skin[3 * n] > 0) { outside.push_back(int(n)); box.merge(at[n]); }
    }
    const double across = box.size().norm(), hand = std::min(6., .1 * across);
    uint32_t     seed   = 5;
    auto random = [&seed] { seed = seed * 1664525u + 1013904223u; return double(seed >> 8) / (1 << 24); };
    auto patch  = [&](const Vec3d &middle) {
        std::vector<int> nodes;
        for (int n : outside) if ((at[n] - middle).cwiseAbs().maxCoeff() <= hand) nodes.push_back(n);
        return nodes;
    };
    std::vector<Values> loads;
    for (int tries = 0; tries < 100 * count && int(loads.size()) < count; ++tries) {
        const Vec3d a = at[outside[size_t(random() * outside.size())]], b = at[outside[size_t(random() * outside.size())]];
        const Vec3d push{ random() * 2 - 1, random() * 2 - 1, random() * 2 - 1 };
        if ((a - b).norm() < .45 * across || push.norm() > 1 || push.norm() < .1) continue;
        const std::vector<int> held = patch(a), pushed = patch(b);
        if (held.size() < 4 || pushed.size() < 4) continue;
        Values    f(3 * L.nodes(), 0.);
        double total = 0;
        for (int n : pushed) total += skin[3 * n];
        Eigen::Matrix<double, 6, 6> M = Eigen::Matrix<double, 6, 6>::Zero();
        Eigen::Matrix<double, 6, 1> need = Eigen::Matrix<double, 6, 1>::Zero();
        auto moves = [&](int n) {
            Eigen::Matrix<double, 3, 6> m;
            const Vec3d x = at[n] - a;
            m << 1, 0, 0, 0, x.z(), -x.y(), 0, 1, 0, -x.z(), 0, x.x(), 0, 0, 1, x.y(), -x.x(), 0;
            return m;
        };
        for (int n : pushed) {
            const Vec3d force = push.normalized() * skin[3 * n] / total;
            for (int d = 0; d < 3; ++d) f[3 * n + d] += force[d];
            need -= moves(n).transpose() * force;
        }
        for (int n : held) M += skin[3 * n] * moves(n).transpose() * moves(n);
        M.diagonal().array() += 1e-9 * M.trace();
        const Eigen::Matrix<double, 6, 1> back = M.ldlt().solve(need);
        for (int n : held) {
            const Vec3d force = skin[3 * n] * moves(n) * back;
            for (int d = 0; d < 3; ++d) f[3 * n + d] += force[d];
        }
        loads.push_back(std::move(f));
    }
    return loads;
}

} // namespace

std::optional<double> stiffness_against_solid(const PrintObject &object, const std::function<void()> &throw_if_canceled)
{
    const NonplanarMode mode = object.config().nonplanar_mode.value;
    if (object.layers().empty() || (mode != NonplanarMode::Off && !curved_tops_mode(mode)) || !object.conformal().patches.empty()) return {};
    BoundingBox box;
    double      volume = 0;
    for (const Layer *layer : object.layers()) { box.merge(get_extents(layer->lslices)); volume += area(layer->lslices) * SCALING_FACTOR * SCALING_FACTOR * layer->height; }
    if (!box.defined || volume <= 0) return {};
    const double floor = object.layers().front()->bottom_z();
    const Vec2d  size  = unscale(box.max) - unscale(box.min);
    const double tall  = object.layers().back()->print_z - floor;

    std::vector<Slab> outlines;
    std::vector<Bead> beads;
    const Vec2d       origin = unscale(box.min);
    for (const Layer *layer : object.layers()) {
        outlines.push_back({ layer->bottom_z() - floor, layer->print_z - floor, layer });
        for (const LayerRegion *region : layer->regions()) {
            collect(region->perimeters, layer->print_z - floor, floor, origin, beads);
            collect(region->fills, layer->print_z - floor, floor, origin, beads);
        }
    }
    std::map<std::pair<int, int>, Slab> levels;
    for (const Bead &b : beads)
        if (!b.sparse) {
            Slab &slab = levels.try_emplace({ int(std::lround(b.top * 50)), int(std::lround(b.height * 50)) }, Slab{ std::max(0., b.top - b.height), b.top }).first->second;
            slab.beads.push_back(&b);
        }
    std::vector<Slab> lines;
    for (auto &[key, slab] : levels) lines.push_back(std::move(slab));

    Cells solid, printed;
    solid.h  = std::max(1., std::cbrt(volume / 9000.));
    solid.s  = std::clamp(int(std::ceil(solid.h / 0.5)), 2, 5);
    solid.nx = int(std::ceil(size.x() / solid.h + 1e-6)); solid.ny = int(std::ceil(size.y() / solid.h + 1e-6)); solid.nz = int(std::ceil(tall / solid.h - 1e-6));
    solid.solid.assign(solid.n() * solid.s * solid.s * solid.s, 0.f);
    printed = solid;
    fill_slabs(solid, outlines, throw_if_canceled, [&](const Slab &slab, std::vector<float> &share) { cover_outline(solid, slab.layer->lslices, origin, share); });
    fill_slabs(printed, lines, throw_if_canceled, [&](const Slab &slab, std::vector<float> &share) { cover_beads(printed, slab.beads, share); });
    add_sparse(printed, beads);

    const Solver S = build(solid);
    throw_if_canceled();
    const Level &L = S.levels[0];
    double held = 0;
    for (size_t e = 0; e < L.cell_xyz.size(); e += 3) { const float *f = solid.sub(solid.at(L.cell_xyz[e], L.cell_xyz[e + 1], L.cell_xyz[e + 2])); held = std::accumulate(f, f + solid.s * solid.s * solid.s, held); }
    if (held < .9 * std::accumulate(solid.solid.begin(), solid.solid.end(), 0.)) return {};
    const Values              skin  = skin_of(solid, L);
    const std::vector<Values> loads = holds_and_pushes(L, skin, solid.h, 24);
    if (loads.empty()) return {};
    const Solver           P     = build(printed);
    const Level           &Q     = P.levels[0];
    std::vector<int>       same(Q.nodes());
    double                 reached = 0;
    for (size_t n = 0; n < Q.nodes(); ++n) { same[n] = L.node_at[L.slot(Q.node_xyz[3 * n], Q.node_xyz[3 * n + 1], Q.node_xyz[3 * n + 2])]; if (same[n] >= 0) reached += skin[3 * same[n]]; }
    if (reached < .9 * std::accumulate(skin.begin(), skin.end(), 0.) / 3) return {};
    double sum = 0;
    for (Values f : loads) {
        throw_if_canceled();
        Values u(f.size(), 0.), b(3 * Q.nodes(), 0.), v(3 * Q.nodes(), 0.);
        for (size_t n = 0; n < Q.nodes(); ++n) if (same[n] >= 0) for (int d = 0; d < 3; ++d) b[3 * n + d] = f[3 * size_t(same[n]) + d];
        S.free_of_rigid(f);
        P.free_of_rigid(b);
        if (S.solve(f, u, 1e-2, 200) == 200) return {};
        throw_if_canceled();
        if (P.solve(b, v, 1e-2, 400) == 400) return {};
        sum += std::log(dot(f, u) / dot(b, v));
    }
    return std::isfinite(sum) ? std::optional<double>(std::exp(sum / loads.size())) : std::nullopt;
}

} // namespace Slic3r
