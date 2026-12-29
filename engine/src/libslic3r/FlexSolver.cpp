#include "FlexSolver.hpp"

#include <Eigen/Cholesky>
#include <Eigen/Dense>
#include <Eigen/Eigenvalues>

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <utility>

namespace Slic3r {

namespace {

constexpr int    Modes       = 8;
constexpr int    ModeRounds  = 3;
constexpr int    LeastNodes  = 64;
constexpr int    DirectNodes = 90;
constexpr int    MostSteps   = 80;
constexpr int    WarpRounds  = 4;
constexpr double LoadLeft    = 0.02;
constexpr double WarpLeft    = 0.005;
constexpr double FirstLeft   = 0.1;
constexpr double LeastLeft   = 0.05;
constexpr double MostLeft    = 0.5;
constexpr double Poisson     = 0.35;
constexpr float  Hold        = 10.f;

using Field = std::vector<float>;
using Exact = std::vector<double>;
using Brick = Eigen::Matrix<double, 24, 24>;

template<class F> void each(size_t count, size_t grain, const F &use)
{
    tbb::parallel_for(tbb::blocked_range<size_t>(0, count, grain), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t i = range.begin(); i < range.end(); ++i)
            use(i);
    });
}

Eigen::MatrixXd strain_of(const std::array<Eigen::Vector3d, 8> &slopes, int count)
{
    Eigen::MatrixXd B = Eigen::MatrixXd::Zero(6, 3 * count);
    for (int c = 0; c < count; ++c) {
        const Eigen::Vector3d &g = slopes[c];
        B.block<6, 3>(0, 3 * c) << g.x(), 0., 0., 0., g.y(), 0., 0., 0., g.z(), 0., g.z(), g.y(), g.z(), 0., g.x(), g.y(), g.x(), 0.;
    }
    return B;
}

std::array<Eigen::Vector3d, 8> corner_slopes(const Eigen::Vector3d &q)
{
    std::array<Eigen::Vector3d, 8> out;
    for (int c = 0; c < 8; ++c) {
        const Eigen::Vector3d s(c & 1 ? 1. : -1., c & 2 ? 1. : -1., c & 4 ? 1. : -1.), f = Eigen::Vector3d::Ones() + s.cwiseProduct(q);
        out[c] = 0.25 * Eigen::Vector3d(s.x() * f.y() * f.z(), s.y() * f.x() * f.z(), s.z() * f.x() * f.y());
    }
    return out;
}

template<class F> void each_gauss_point(const F &use)
{
    const double g = 1. / std::sqrt(3.);
    for (int c = 0; c < 8; ++c)
        use(Eigen::Vector3d(c & 1 ? g : -g, c & 2 ? g : -g, c & 4 ? g : -g));
}

Eigen::Matrix<double, 6, 6> hooke()
{
    Eigen::Matrix<double, 6, 6> C = Eigen::Matrix<double, 6, 6>::Zero();
    C.topLeftCorner<3, 3>().setConstant(Poisson);
    for (int i = 0; i < 3; ++i) {
        C(i, i)         = 1. - Poisson;
        C(i + 3, i + 3) = 0.5 - Poisson;
    }
    return C / ((1. + Poisson) * (1. - 2. * Poisson));
}

Brick elastic_brick()
{
    const Eigen::Matrix<double, 6, 6> C = hooke();
    Eigen::MatrixXd K = Eigen::MatrixXd::Zero(24, 24), side = Eigen::MatrixXd::Zero(24, 9), inner = Eigen::MatrixXd::Zero(9, 9);
    each_gauss_point([&](const Eigen::Vector3d &q) {
        std::array<Eigen::Vector3d, 8> bubble;
        for (int d = 0; d < 3; ++d)
            bubble[d] = -4. * q[d] * Eigen::Vector3d::Unit(d);
        const Eigen::MatrixXd B = strain_of(corner_slopes(q), 8), G = strain_of(bubble, 3);
        K += 0.125 * B.transpose() * C * B;
        side += 0.125 * B.transpose() * C * G;
        inner += 0.125 * G.transpose() * C * G;
    });
    return K - side * inner.ldlt().solve(side.transpose());
}

Brick smooth_brick()
{
    Brick K = Brick::Zero();
    each_gauss_point([&K](const Eigen::Vector3d &q) {
        const std::array<Eigen::Vector3d, 8> g = corner_slopes(q);
        for (int a = 0; a < 8; ++a)
            for (int b = 0; b < 8; ++b)
                K.block<3, 3>(3 * a, 3 * b).diagonal().array() += 0.125 * g[a].dot(g[b]);
    });
    return K;
}

struct Element
{
    Brick                               full;
    std::array<Eigen::Matrix3f, 8>      blocks;
    float                               diagonal;
    float                               fastest;

    explicit Element(const Brick &K) : full(K), diagonal(float(K(0, 0)))
    {
        double top = 0.;
        for (int q = 0; q < 8; ++q) {
            Eigen::Matrix3d m = Eigen::Matrix3d::Zero();
            for (int d = 0; d < 3; ++d)
                for (int e = 0; e < 3; ++e)
                    for (int a = 0; a < 8; ++a)
                        for (int b = 0; b < 8; ++b)
                            m(d, e) += K(3 * a + d, 3 * b + e) * sign(a & (q ^ 1 << d)) * sign(b & (q ^ 1 << e)) / 64.;
            blocks[q] = m.cast<float>();
            top       = std::max(top, 8. * Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d>(m).eigenvalues()[2]);
        }
        fastest = float(top) / diagonal;
    }

    static double sign(int bits) { return (bits ^ bits >> 1 ^ bits >> 2) & 1 ? -1. : 1.; }
};

template<int N, class T> struct Corners
{
    alignas(32) T v[8][3 * N];

    void load(const T *u, const std::array<int, 8> &nodes)
    {
        for (int c = 0; c < 8; ++c)
            std::copy_n(u + size_t(nodes[c]) * 3 * N, 3 * N, v[c]);
    }
    void turn()
    {
        for (int bit = 1; bit < 8; bit <<= 1)
            for (int c = 0; c < 8; ++c)
                if (!(c & bit))
                    for (int k = 0; k < 3 * N; ++k) {
                        const T a = v[c][k], b = v[c | bit][k];
                        v[c][k]       = a + b;
                        v[c | bit][k] = a - b;
                    }
    }
    void bend(const Element &element, Corners &out) const
    {
        for (int q = 0; q < 8; ++q) {
            const Eigen::Matrix3f &m = element.blocks[q];
            const T               *x = v[q ^ 1], *y = v[q ^ 2] + N, *z = v[q ^ 4] + 2 * N;
            for (int d = 0; d < 3; ++d) {
                T      *o = out.v[q ^ 1 << d] + d * N;
                const T a = m(d, 0), b = m(d, 1), c = m(d, 2);
                for (int k = 0; k < N; ++k)
                    o[k] = a * x[k] + b * y[k] + c * z[k];
            }
        }
    }
};

struct Level
{
    std::array<int, 3>                                size;
    std::vector<int>                                  id;
    std::vector<std::array<int, 3>>                   at;
    std::vector<std::array<int, 8>>                   nodes;
    Field                                             weight;
    Field                                             spring;
    Field                                             inverse;
    std::array<std::vector<std::pair<size_t, size_t>>, 4> pencils;

    size_t count() const { return at.size(); }
    size_t slot(int x, int y, int z) const { return size_t(x) + size_t(size[0] + 1) * (size_t(y) + size_t(size[1] + 1) * size_t(z)); }
    int    node(int x, int y, int z) const
    {
        return x < 0 || y < 0 || z < 0 || x > size[0] || y > size[1] || z > size[2] ? -1 : id[slot(x, y, z)];
    }

    Level(const std::array<int, 3> &size, const std::vector<std::array<int, 3>> &cells, Field weights) : size(size), weight(std::move(weights))
    {
        id.assign(slot(0, 0, size[2] + 1), -1);
        for (const std::array<int, 3> &p : cells)
            for (int c = 0; c < 8; ++c)
                id[slot(p[0] + (c & 1), p[1] + (c >> 1 & 1), p[2] + (c >> 2))] = 0;
        size_t s = 0;
        for (int z = 0; z <= size[2]; ++z)
            for (int y = 0; y <= size[1]; ++y)
                for (int x = 0; x <= size[0]; ++x, ++s)
                    if (id[s] == 0) {
                        id[s] = int(at.size());
                        at.push_back({ x, y, z });
                    }
        spring.assign(count(), 0.f);
        inverse.assign(count(), 0.f);
        nodes.resize(cells.size());
        for (size_t e = 0; e < cells.size(); ++e) {
            const std::array<int, 3> &p = cells[e];
            for (int c = 0; c < 8; ++c)
                inverse[nodes[e][c] = id[slot(p[0] + (c & 1), p[1] + (c >> 1 & 1), p[2] + (c >> 2))]] += weight[e];
            auto &rows = pencils[(p[1] & 1) + 2 * (p[2] & 1)];
            if (e == 0 || cells[e - 1][1] != p[1] || cells[e - 1][2] != p[2])
                rows.emplace_back(e, e);
            rows.back().second = e + 1;
        }
    }

    void close(const Element &element)
    {
        for (size_t n = 0; n < count(); ++n)
            inverse[n] = 1.f / (element.diagonal * inverse[n] + spring[n]);
    }
};

class Solver
{
public:
    Solver(const FlexGrid &grid, const std::vector<size_t> &cells, const std::vector<size_t> &held, const Element &element) : m_element(element)
    {
        std::array<int, 3>              size = grid.size;
        std::vector<std::array<int, 3>> at;
        Field                           weight;
        for (size_t i : cells) {
            at.push_back({ int(i % size[0]), int(i / size[0] % size[1]), int(i / size[0] / size[1]) });
            weight.emplace_back(grid.plastic[i]);
        }
        m_levels.emplace_back(size, at, std::move(weight));
        for (size_t e = 0, h = 0; e < cells.size(); ++e) {
            while (h < held.size() && held[h] < cells[e])
                ++h;
            if (h < held.size() && held[h] == cells[e])
                for (int n : m_levels.front().nodes[e])
                    m_levels.front().spring[n] += Hold * element.diagonal;
        }
        for (float scale = 0.25f; m_levels.back().count() > size_t(DirectNodes) && std::max({ size[0], size[1], size[2] }) > 1; ) {
            const Level       &fine = m_levels.back();
            std::array<int, 3> half{ (size[0] + 1) / 2, (size[1] + 1) / 2, (size[2] + 1) / 2 };
            Field              sum(size_t(half[0]) * half[1] * half[2], 0.f);
            const auto         slot = [&half](const std::array<int, 3> &p) { return size_t(p[0] / 2) + size_t(half[0]) * (size_t(p[1] / 2) + size_t(half[1]) * size_t(p[2] / 2)); };
            for (size_t e = 0; e < at.size(); ++e)
                sum[slot(at[e])] += scale * fine.weight[e];
            std::vector<std::array<int, 3>> next;
            Field                           weights;
            for (size_t i = 0; i < sum.size(); ++i)
                if (sum[i] > 0.f) {
                    next.push_back({ int(i % half[0]), int(i / half[0] % half[1]), int(i / half[0] / half[1]) });
                    weights.emplace_back(sum[i]);
                }
            size = half;
            at   = std::move(next);
            Level coarse(size, at, std::move(weights));
            for (size_t n = 0; n < fine.count(); ++n)
                if (fine.spring[n] > 0.f)
                    each_parent(fine, coarse, n, [&](int p, float share) { coarse.spring[p] += share * fine.spring[n]; });
            m_levels.emplace_back(std::move(coarse));
        }
        for (Level &l : m_levels)
            l.close(element);
        const Level    &last = m_levels.back();
        Eigen::MatrixXd A    = Eigen::MatrixXd::Zero(3 * last.count(), 3 * last.count());
        for (size_t e = 0; e < last.nodes.size(); ++e)
            for (int a = 0; a < 8; ++a)
                for (int b = 0; b < 8; ++b)
                    A.block<3, 3>(3 * last.nodes[e][a], 3 * last.nodes[e][b]) += last.weight[e] * element.full.block<3, 3>(3 * a, 3 * b);
        for (size_t n = 0; n < last.count(); ++n)
            A.block<3, 3>(3 * n, 3 * n).diagonal().array() += last.spring[n];
        A.diagonal().array() += 1e-6 * A.diagonal().maxCoeff();
        m_direct.compute(A);
    }

    const Level &top() const { return m_levels.front(); }

    template<int N, class T> void apply(const Level &l, const std::vector<T> &u, std::vector<T> &out) const
    {
        each(l.count(), 4096, [&](size_t n) {
            for (int k = 0; k < 3 * N; ++k)
                out[n * 3 * N + k] = l.spring[n] * u[n * 3 * N + k];
        });
        for (const auto &rows : l.pencils)
            each(rows.size(), 32, [&](size_t r) {
                Corners<N, T> v, f;
                for (size_t e = rows[r].first; e < rows[r].second; ++e) {
                    v.load(u.data(), l.nodes[e]);
                    v.turn();
                    v.bend(m_element, f);
                    f.turn();
                    for (int c = 0; c < 8; ++c) {
                        T *o = out.data() + size_t(l.nodes[e][c]) * 3 * N;
                        for (int k = 0; k < 3 * N; ++k)
                            o[k] += l.weight[e] * f.v[c][k];
                    }
                }
            });
    }

    template<int N> std::array<double, N> dots(const Exact &a, const Exact &b) const
    {
        constexpr size_t                    Chunk = 2048;
        const size_t                        count = top().count();
        std::vector<std::array<double, N>> parts((count + Chunk - 1) / Chunk);
        each(parts.size(), 1, [&](size_t p) {
            std::array<double, N> &sum = parts[p];
            sum.fill(0.);
            for (size_t i = 3 * p * Chunk; i < 3 * std::min(count, (p + 1) * Chunk); ++i)
                for (int k = 0; k < N; ++k)
                    sum[k] += a[i * N + k] * b[i * N + k];
        });
        std::array<double, N> out{};
        for (const std::array<double, N> &p : parts)
            for (int k = 0; k < N; ++k)
                out[k] += p[k];
        return out;
    }

    template<int N> int solve(const Exact &f, Exact &u, const std::array<double, N> &tolerance, const std::function<void()> &check) const
    {
        const Level &l = top();
        Exact        r(f.size()), z(f.size()), p(f.size(), 0.), q(f.size());
        Field        rest(f.size()), guess(f.size());
        apply<N>(l, u, q);
        each(r.size(), 8192, [&](size_t i) { r[i] = f[i] - q[i]; });
        const std::array<double, N> goal = dots<N>(f, f);
        std::array<double, N>       old{};
        int                         step = 0;
        for (; step < MostSteps; ++step) {
            const std::array<double, N> left = dots<N>(r, r);
            bool                        done = true;
            for (int k = 0; k < N; ++k)
                done &= left[k] <= tolerance[k] * tolerance[k] * goal[k];
            if (done)
                break;
            check();
            std::array<double, N> size;
            for (int k = 0; k < N; ++k)
                size[k] = left[k] > 0. ? std::sqrt(left[k]) : 1.;
            each(r.size() / N, 4096, [&](size_t i) {
                for (int k = 0; k < N; ++k)
                    rest[i * N + k] = float(r[i * N + k] / size[k]);
            });
            cycle<N>(0, rest, guess);
            each(r.size() / N, 4096, [&](size_t i) {
                for (int k = 0; k < N; ++k)
                    z[i * N + k] = size[k] * guess[i * N + k];
            });
            const std::array<double, N> now = dots<N>(r, z);
            std::array<double, N>       beta, alpha;
            for (int k = 0; k < N; ++k)
                beta[k] = old[k] > 0. ? now[k] / old[k] : 0.;
            old = now;
            each(p.size() / N, 4096, [&](size_t i) {
                for (int k = 0; k < N; ++k)
                    p[i * N + k] = z[i * N + k] + beta[k] * p[i * N + k];
            });
            apply<N>(l, p, q);
            const std::array<double, N> stiff = dots<N>(p, q);
            for (int k = 0; k < N; ++k)
                alpha[k] = stiff[k] > 0. ? now[k] / stiff[k] : 0.;
            each(p.size() / N, 4096, [&](size_t i) {
                for (int k = 0; k < N; ++k) {
                    u[i * N + k] += alpha[k] * p[i * N + k];
                    r[i * N + k] -= alpha[k] * q[i * N + k];
                }
            });
        }
        return step;
    }

    template<int N> void cycle(size_t depth, const Field &f, Field &u) const
    {
        const Level &l = m_levels[depth];
        if (depth + 1 == m_levels.size()) {
            using Rows = Eigen::Matrix<float, Eigen::Dynamic, N, N == 1 ? Eigen::ColMajor : Eigen::RowMajor>;
            Eigen::Map<Rows>(u.data(), f.size() / N, N) = m_direct.solve(Eigen::Map<const Rows>(f.data(), f.size() / N, N).template cast<double>()).template cast<float>();
            return;
        }
        Field rest(f.size()), step(f.size());
        std::fill(u.begin(), u.end(), 0.f);
        smooth<N>(l, f, u, rest, step, true);
        apply<N>(l, u, rest);
        const Level &next = m_levels[depth + 1];
        Field        down(next.count() * 3 * N), up(down.size());
        each(next.count(), 512, [&](size_t n) {
            float sum[3 * N] = {};
            for (int c = 0; c < 27; ++c) {
                const int dx = c % 3 - 1, dy = c / 3 % 3 - 1, dz = c / 9 - 1;
                const int i  = l.node(2 * next.at[n][0] + dx, 2 * next.at[n][1] + dy, 2 * next.at[n][2] + dz);
                if (i < 0)
                    continue;
                const float share = 1.f / float(1 << (std::abs(dx) + std::abs(dy) + std::abs(dz)));
                for (int k = 0; k < 3 * N; ++k)
                    sum[k] += share * (f[size_t(i) * 3 * N + k] - rest[size_t(i) * 3 * N + k]);
            }
            std::copy_n(sum, 3 * N, down.data() + n * 3 * N);
        });
        cycle<N>(depth + 1, down, up);
        each(l.count(), 1024, [&](size_t n) {
            each_parent(l, next, n, [&](int p, float share) {
                for (int k = 0; k < 3 * N; ++k)
                    u[n * 3 * N + k] += share * up[size_t(p) * 3 * N + k];
            });
        });
        smooth<N>(l, f, u, rest, step, false);
    }

private:
    const Element              &m_element;
    std::vector<Level>          m_levels;
    Eigen::LLT<Eigen::MatrixXd> m_direct;

    template<class F> static void each_parent(const Level &fine, const Level &coarse, size_t n, const F &use)
    {
        const std::array<int, 3> &p = fine.at[n];
        const float share = 1.f / float(1 << ((p[0] & 1) + (p[1] & 1) + (p[2] & 1)));
        for (int dz = 0; dz <= (p[2] & 1); ++dz)
            for (int dy = 0; dy <= (p[1] & 1); ++dy)
                for (int dx = 0; dx <= (p[0] & 1); ++dx)
                    if (const int id = coarse.id[coarse.slot(p[0] / 2 + dx, p[1] / 2 + dy, p[2] / 2 + dz)]; id >= 0)
                        use(id, share);
    }

    template<int N> void smooth(const Level &l, const Field &f, Field &u, Field &rest, Field &step, bool from_zero) const
    {
        const float middle = m_element.fastest * 7.f / 12.f, spread = m_element.fastest * 5.f / 12.f;
        const float ratio = spread / middle, next = 1.f / (2.f / ratio - ratio);
        if (!from_zero)
            apply<N>(l, u, rest);
        each(l.count(), 2048, [&](size_t n) {
            for (size_t i = n * 3 * N; i < (n + 1) * 3 * N; ++i) {
                step[i] = l.inverse[n] * (from_zero ? f[i] : f[i] - rest[i]) / middle;
                u[i] += step[i];
            }
        });
        apply<N>(l, u, rest);
        each(l.count(), 2048, [&](size_t n) {
            for (size_t i = n * 3 * N; i < (n + 1) * 3 * N; ++i)
                u[i] += next * ratio * step[i] + 2.f * next / spread * l.inverse[n] * (f[i] - rest[i]);
        });
    }
};

Eigen::Matrix<double, 3, 6> rigid_moves(const Level &l, size_t n)
{
    const Eigen::Vector3d p = Eigen::Vector3d(l.at[n][0], l.at[n][1], l.at[n][2]) - 0.5 * Eigen::Vector3d(l.size[0], l.size[1], l.size[2]);
    Eigen::Matrix<double, 3, 6> m;
    m << 1., 0., 0., 0., p.z(), -p.y(), 0., 1., 0., -p.z(), 0., p.x(), 0., 0., 1., p.y(), -p.x(), 0.;
    return m;
}

template<int N> void remove_rigid(const Level &l, const Field &share, bool loads, Exact &v)
{
    Eigen::Matrix<double, 6, 6> mass = Eigen::Matrix<double, 6, 6>::Zero();
    Eigen::Matrix<double, 6, N> sum  = Eigen::Matrix<double, 6, N>::Zero();
    using Rows = Eigen::Matrix<double, 3, N, N == 1 ? Eigen::ColMajor : Eigen::RowMajor>;
    for (size_t n = 0; n < l.count(); ++n) {
        const Eigen::Matrix<double, 3, 6> m = rigid_moves(l, n);
        mass += share[n] * m.transpose() * m;
        sum += (loads ? 1. : share[n]) * m.transpose() * Eigen::Map<const Rows>(v.data() + n * 3 * N);
    }
    const Eigen::Matrix<double, 6, N> back = mass.ldlt().solve(sum);
    each(l.count(), 2048, [&](size_t n) {
        Eigen::Map<Rows>(v.data() + n * 3 * N) -= (loads ? share[n] : 1.) * rigid_moves(l, n) * back;
    });
}

Field skin_of(const FlexGrid &grid, const std::vector<size_t> &cells, const Level &l)
{
    const std::array<int, 3> m{ grid.size[0] + 2, grid.size[1] + 2, grid.size[2] + 2 };
    const std::array<int, 6> side{ 1, -1, m[0], -m[0], m[0] * m[1], -m[0] * m[1] };
    std::vector<uint8_t>     open(size_t(m[0]) * m[1] * m[2], 1);
    const auto               slot = [&](size_t i) {
        return size_t(i % grid.size[0] + 1) + size_t(m[0]) * (size_t(i / grid.size[0] % grid.size[1] + 1) + size_t(m[1]) * size_t(i / grid.size[0] / grid.size[1] + 1));
    };
    for (size_t i : cells)
        open[slot(i)] = 0;
    std::vector<size_t> front{ 0 };
    open[0] = 2;
    while (!front.empty()) {
        const size_t p = front.back();
        front.pop_back();
        for (int s : side)
            if (const size_t q = p + size_t(s); q < open.size() && open[q] == 1) {
                open[q] = 2;
                front.emplace_back(q);
            }
    }
    Field  skin(l.count(), 0.f);
    double total = 0.;
    for (size_t e = 0; e < cells.size(); ++e)
        for (int s = 0; s < 6; ++s)
            if (open[slot(cells[e]) + size_t(side[s])] == 2)
                for (int c = 0; c < 8; ++c)
                    if ((c >> s / 2 & 1) == (s % 2 == 0))
                        skin[l.nodes[e][c]] += 1.f, total += 1.;
    for (float &v : skin)
        v /= float(total);
    return skin;
}

template<int N> void read_stress(const Level &l, const Element &element, const Exact &u, const std::array<double, N> &share, const std::vector<size_t> &cells, Field &out)
{
    each(cells.size(), 1024, [&](size_t e) {
        Corners<N, double> v, f;
        v.load(u.data(), l.nodes[e]);
        v.turn();
        v.bend(element, f);
        double sum = 0.;
        for (int k = 0; k < N; ++k) {
            double energy = 0.;
            for (int c = 0; c < 8; ++c)
                for (int d = 0; d < 3; ++d)
                    energy += v.v[c][d * N + k] * f.v[c][d * N + k];
            sum += share[k] * energy;
        }
        out[cells[e]] = float(std::sqrt(std::max(0., sum)));
    });
}

template<int N> void read_tensors(const Level &l, const Exact &u, const std::array<double, N> &share, FlexSamples &samples)
{
    static const Eigen::Matrix<double, 6, 24> pull = hooke() * strain_of(corner_slopes(Eigen::Vector3d::Zero()), 8);
    const size_t                              from = samples.weight.size();
    samples.cases = N;
    samples.weight.insert(samples.weight.end(), l.weight.begin(), l.weight.end());
    samples.stress.resize(samples.weight.size() * N);
    each(l.nodes.size(), 1024, [&](size_t e) {
        for (int k = 0; k < N; ++k) {
            Eigen::Matrix<double, 24, 1> bent;
            for (int c = 0; c < 8; ++c)
                for (int d = 0; d < 3; ++d)
                    bent[3 * c + d] = u[(size_t(l.nodes[e][c]) * 3 + d) * N + k];
            Eigen::Map<Eigen::Matrix<float, 6, 1>>(samples.stress[(from + e) * N + k].data()) = (std::sqrt(std::max(0., share[k])) * (pull * bent)).template cast<float>();
        }
    });
}

void shake(const FlexGrid &grid, const std::vector<size_t> &cells, const Solver &solver, const Element &element, bool held, const std::function<void()> &check, Field &out,
           FlexSamples *samples)
{
    using Square = Eigen::Matrix<double, Modes, Modes>;
    const Level &l    = solver.top();
    const Field  skin = skin_of(grid, cells, l);
    const size_t rows = 3 * l.count();
    Exact        u(rows * Modes), f(u.size()), ku(u.size());
    uint32_t     seed = 1;
    for (double &v : u) {
        seed = seed * 1664525u + 1013904223u;
        v    = double(seed >> 8) / double(1 << 23) - 1.;
    }
    const auto drift  = [&](Exact &v) { if (!held) remove_rigid<Modes>(l, skin, false, v); };
    const auto weigh  = [&](const Exact &from, Exact &to) {
        each(l.count(), 4096, [&](size_t n) {
            for (size_t i = n * 3 * Modes; i < (n + 1) * 3 * Modes; ++i)
                to[i] = skin[n] * from[i];
        });
    };
    const auto square = [&](const Exact &a, const Exact &b) {
        constexpr size_t    Chunk = 2048;
        std::vector<Square> parts((rows + Chunk - 1) / Chunk, Square::Zero());
        using Rows = Eigen::Matrix<double, Eigen::Dynamic, Modes, Eigen::RowMajor>;
        each(parts.size(), 1, [&](size_t p) {
            const size_t from = p * Chunk, count = std::min(rows, from + Chunk) - from;
            parts[p] = Eigen::Map<const Rows>(a.data() + from * Modes, count, Modes).transpose() * Eigen::Map<const Rows>(b.data() + from * Modes, count, Modes);
        });
        Square sum = Square::Zero();
        for (const Square &p : parts)
            sum += p;
        return Square(0.5 * (sum + sum.transpose()));
    };
    drift(u);
    std::array<double, Modes> share{};
    std::array<double, Modes> tolerance;
    tolerance.fill(FirstLeft);
    for (int round = 0; round < ModeRounds; ++round) {
        if (round > 0)
            for (int k = 0; k < Modes; ++k)
                tolerance[k] = std::min(MostLeft, LeastLeft * share[0] / share[k]);
        weigh(u, f);
        if (round > 0)
            each(rows, 4096, [&](size_t i) {
                for (int k = 0; k < Modes; ++k)
                    u[i * Modes + k] *= share[k];
            });
        else
            std::fill(u.begin(), u.end(), 0.);
        solver.solve<Modes>(f, u, tolerance, check);
        drift(u);
        solver.apply<Modes>(l, u, ku);
        weigh(u, f);
        const Eigen::GeneralizedSelfAdjointEigenSolver<Square> split(square(u, ku), square(u, f));
        if (split.info() != Eigen::Success || !(split.eigenvalues()[0] > 0.))
            return;
        const Square mix = split.eigenvectors().transpose();
        each(rows, 1024, [&](size_t i) {
            Eigen::Map<Eigen::Matrix<double, Modes, 1>> row(u.data() + i * Modes);
            row = (mix * row).eval();
        });
        for (int k = 0; k < Modes; ++k)
            share[k] = 1. / split.eigenvalues()[k];
    }
    read_stress<Modes>(l, element, u, share, cells, out);
    if (samples != nullptr)
        read_tensors<Modes>(l, u, share, *samples);
}

void push(const FlexLoads &loads, const std::vector<int> &body, int which, const std::vector<size_t> &cells, const Solver &solver, const Element &element, bool held,
          const std::function<void()> &check, Field &out, FlexSamples *samples)
{
    const Level &l = solver.top();
    Exact        f(3 * l.count(), 0.), u(f.size(), 0.);
    Field        mass(l.count(), 0.f);
    for (size_t e = 0; e < cells.size(); ++e)
        for (int n : l.nodes[e])
            mass[n] += l.weight[e];
    for (const FlexLoads::Push &p : loads.pushed)
        for (size_t c : p.cells)
            if (body[c] == which) {
                const size_t e = size_t(std::lower_bound(cells.begin(), cells.end(), c) - cells.begin());
                for (int n : l.nodes[e])
                    Eigen::Map<Eigen::Vector3d>(f.data() + 3 * size_t(n)) += p.force.cast<double>() / double(8 * p.cells.size());
            }
    if (!held)
        remove_rigid<1>(l, mass, true, f);
    solver.solve<1>(f, u, { LoadLeft }, check);
    read_stress<1>(l, element, u, { 1. }, cells, out);
    if (samples != nullptr)
        read_tensors<1>(l, u, { 1. }, *samples);
}

std::vector<std::vector<size_t>> bodies_of(const FlexGrid &grid, std::vector<int> &body)
{
    std::vector<std::vector<size_t>> out;
    body.assign(grid.cells(), -1);
    const std::array<size_t, 3> stride{ 1, size_t(grid.size[0]), size_t(grid.size[0]) * grid.size[1] };
    for (size_t s = 0; s < grid.cells(); ++s) {
        if (body[s] >= 0 || grid.plastic[s] < LeastPlastic)
            continue;
        std::vector<size_t> cells{ s };
        body[s] = int(out.size());
        for (size_t i = 0; i < cells.size(); ++i)
            for (int d = 0; d < 3; ++d) {
                const size_t c = cells[i];
                const int    at = int(c / stride[d] % grid.size[d]);
                for (int side : { -1, 1 })
                    if (at + side >= 0 && at + side < grid.size[d])
                        if (const size_t n = c + size_t(side) * stride[d]; body[n] < 0 && grid.plastic[n] >= LeastPlastic) {
                            body[n] = int(out.size());
                            cells.emplace_back(n);
                        }
            }
        std::sort(cells.begin(), cells.end());
        out.emplace_back(std::move(cells));
    }
    return out;
}

}

float stress_above(const FlexGrid &grid, const std::vector<float> &stress, const std::vector<size_t> &cells, double share)
{
    std::vector<std::pair<float, float>> order;
    double                               total = 0.;
    for (size_t i : cells) {
        order.emplace_back(stress[i], grid.plastic[i]);
        total += grid.plastic[i];
    }
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    double sum = 0.;
    for (const auto &[value, plastic] : order)
        if (sum += plastic; sum >= share * total)
            return value;
    return 0.f;
}

std::vector<float> flex_stress(const FlexGrid &grid, const FlexLoads &loads, const std::function<void()> &throw_if_canceled, FlexSamples *samples)
{
    static const Element element(elastic_brick());
    Field                out(grid.cells(), 0.f);
    std::vector<int>     body;
    const std::vector<std::vector<size_t>> bodies = bodies_of(grid, body);
    std::vector<size_t>                    held   = loads.held;
    std::sort(held.begin(), held.end());
    held.erase(std::unique(held.begin(), held.end()), held.end());
    if (samples != nullptr)
        *samples = { 0, loads.pushed.empty(), {}, {} };
    for (size_t b = 0; b < bodies.size(); ++b) {
        const std::vector<size_t> &cells = bodies[b];
        const auto here = [&](size_t c) { return body[c] == int(b); };
        const bool fixed  = std::any_of(held.begin(), held.end(), here);
        const bool pushed = std::any_of(loads.pushed.begin(), loads.pushed.end(), [&](const FlexLoads::Push &p) { return std::any_of(p.cells.begin(), p.cells.end(), here); });
        if (!pushed && !loads.pushed.empty())
            continue;
        throw_if_canceled();
        const Solver solver(grid, cells, held, element);
        if (solver.top().count() < size_t(LeastNodes))
            continue;
        if (pushed)
            push(loads, body, int(b), cells, solver, element, fixed, throw_if_canceled, out, samples);
        else {
            const size_t from = samples != nullptr ? samples->stress.size() : 0;
            shake(grid, cells, solver, element, fixed, throw_if_canceled, out, samples);
            if (const float top = stress_above(grid, out, cells, 0.05); top > 0.f) {
                for (size_t c : cells)
                    out[c] /= top;
                if (samples != nullptr)
                    for (size_t i = from; i < samples->stress.size(); ++i)
                        for (float &v : samples->stress[i])
                            v /= top;
            }
        }
    }
    return out;
}

std::vector<FlexVec> flex_warp(const FlexGrid &grid, const std::vector<float> &turns, const std::function<void()> &throw_if_canceled)
{
    static const Element element(smooth_brick());
    std::vector<size_t>  cells;
    double               mean = 0.;
    for (size_t i = 0; i < grid.cells(); ++i)
        if (grid.plastic[i] > 0.f) {
            cells.emplace_back(i);
            mean += turns[i];
        }
    std::vector<FlexVec> out(size_t(grid.size[0] + 1) * size_t(grid.size[1] + 1) * size_t(grid.size[2] + 1),
                             FlexVec::Constant(std::numeric_limits<float>::quiet_NaN()));
    if (cells.empty())
        return out;
    mean *= grid.cell / double(cells.size());
    const Solver solver(grid, cells, {}, element);
    const Level &l = solver.top();
    Exact        u(3 * l.count()), f(u.size());
    for (size_t n = 0; n < l.count(); ++n)
        for (int d = 0; d < 3; ++d)
            u[3 * n + d] = mean * l.at[n][d];
    std::vector<Eigen::Matrix3f> aim(cells.size());
    for (int round = 0; round < WarpRounds; ++round) {
        each(cells.size(), 1024, [&](size_t e) {
            Corners<1, double> v;
            v.load(u.data(), l.nodes[e]);
            v.turn();
            Eigen::Matrix3f F;
            for (int k = 0; k < 3; ++k)
                for (int d = 0; d < 3; ++d)
                    F(k, d) = float(-v.v[1 << d][k]);
            const float size = F.norm();
            Eigen::Matrix3f R = Eigen::Matrix3f::Identity();
            if (size > 0.f && F.determinant() > 1e-3f * size * size * size) {
                R = F * (1.7320508f / size);
                for (int i = 0; i < 6; ++i)
                    R = (0.5f * (R + R.inverse().transpose())).eval();
            }
            aim[e] = float(grid.cell) * turns[cells[e]] * R;
        });
        std::fill(f.begin(), f.end(), 0.);
        for (size_t e = 0; e < cells.size(); ++e)
            for (int c = 0; c < 8; ++c)
                for (int d = 0; d < 3; ++d)
                    Eigen::Map<Eigen::Vector3d>(f.data() + 3 * size_t(l.nodes[e][c])) += ((c >> d & 1 ? 0.25f : -0.25f) * l.weight[e] * aim[e].col(d)).cast<double>();
        solver.solve<1>(f, u, { WarpLeft }, throw_if_canceled);
    }
    for (size_t n = 0; n < l.count(); ++n)
        out[l.slot(l.at[n][0], l.at[n][1], l.at[n][2])] = Eigen::Map<const Eigen::Vector3d>(u.data() + 3 * n).cast<float>();
    return out;
}

}
