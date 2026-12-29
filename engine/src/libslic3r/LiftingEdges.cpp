#include "LiftingEdges.hpp"

#include "BoundingBox.hpp"
#include "ExPolygon.hpp"
#include "Layer.hpp"
#include "Polygon.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <list>
#include <cstddef>
#include <vector>

#include <tbb/parallel_for.h>

namespace Slic3r {
namespace {

struct Grid
{
    int                nx, ny, nz;
    std::vector<float> stiffness, strain;
};

using Element = std::array<std::array<float, 24>, 24>;

void shape(const double (&q)[3], double (&grad)[11][3])
{
    for (int n = 0; n < 8; ++n) {
        const double s[3] = { n & 1 ? 1. : -1., n & 2 ? 1. : -1., n & 4 ? 1. : -1. };
        for (int d = 0; d < 3; ++d) {
            grad[n][d] = s[d] / 4.;
            for (int e = 0; e < 3; ++e)
                if (e != d) grad[n][d] *= 1. + s[e] * q[e];
        }
    }
    for (int n = 8; n < 11; ++n)
        for (int d = 0; d < 3; ++d) grad[n][d] = n - 8 == d ? -4. * q[d] : 0.;
}

void brick(Element &out, std::array<float, 24> &load)
{
    const double nu = 0.35, lambda = nu / ((1. + nu) * (1. - 2. * nu)), mu = 0.5 / (1. + nu);
    double       k[33][33] = {};
    load.fill(0.f);
    for (int p = 0; p < 8; ++p) {
        const double g = 1. / std::sqrt(3.);
        const double q[3] = { p & 1 ? g : -g, p & 2 ? g : -g, p & 4 ? g : -g };
        double       b[11][3];
        shape(q, b);
        for (int i = 0; i < 33; ++i) {
            if (i < 24) load[i] += float((3. * lambda + 2. * mu) * b[i / 3][i % 3] / 8.);
            for (int j = 0; j < 33; ++j) {
                const int a = i / 3, c = j / 3, m = i % 3, n = j % 3;
                double    v = lambda * b[a][m] * b[c][n] + mu * b[a][n] * b[c][m];
                if (m == n) v += mu * (b[a][0] * b[c][0] + b[a][1] * b[c][1] + b[a][2] * b[c][2]);
                k[i][j] += v / 8.;
            }
        }
    }
    for (int p = 32; p >= 24; --p)
        for (int i = 0; i < p; ++i) {
            const double f = k[i][p] / k[p][p];
            for (int j = 0; j < p; ++j) k[i][j] -= f * k[p][j];
        }
    for (int i = 0; i < 24; ++i)
        for (int j = 0; j < 24; ++j) out[i][j] = float(k[i][j]);
}

void add_pull(const Grid &g, const Element &K, const std::array<float, 24> &unit, int from, int top, std::vector<float> &pull)
{
    const int mx = g.nx + 1, my = g.ny + 1, mz = top + 1, plane = 3 * mx * my, size = plane * mz;
    int       corner[8];
    for (int n = 0; n < 8; ++n) corner[n] = 3 * ((n & 1) + mx * ((n >> 1 & 1) + my * (n >> 2 & 1)));

    const auto elements = [&](auto &&f) {
        for (int odd = 0; odd < 2; ++odd)
            tbb::parallel_for(0, (top + 1 - odd) / 2, [&](int half) {
                const int z = 2 * half + odd;
                for (int y = 0; y < g.ny; ++y)
                    for (int x = 0; x < g.nx; ++x)
                        if (const float w = g.stiffness[x + size_t(g.nx) * (y + size_t(g.ny) * z)]; w > 0.f)
                            f(w, z, 3 * (x + mx * (y + my * z)));
            });
    };
    const auto apply = [&](const std::vector<float> &u, std::vector<float> &out) {
        std::fill(out.begin(), out.end(), 0.f);
        elements([&](float w, int, int at) {
            float a[24], b[24] = {};
            for (int n = 0; n < 8; ++n)
                for (int d = 0; d < 3; ++d) a[3 * n + d] = w * u[at + corner[n] + d];
            for (int j = 0; j < 24; ++j)
                for (int i = 0; i < 24; ++i) b[i] += K[j][i] * a[j];
            for (int n = 0; n < 8; ++n)
                for (int d = 0; d < 3; ++d) out[at + corner[n] + d] += b[3 * n + d];
        });
    };
    const auto dot = [&](const std::vector<float> &a, const std::vector<float> &b) {
        std::vector<double> part(mz, 0.);
        tbb::parallel_for(0, mz, [&](int z) {
            double s = 0.;
            for (int i = z * plane; i < (z + 1) * plane; ++i) s += double(a[i]) * b[i];
            part[z] = s;
        });
        double s = 0.;
        for (double v : part) s += v;
        return s;
    };

    std::vector<float> force(size, 0.f), diagonal(size, 0.f), u(size, 0.f), out(size), z(size), p(size);
    elements([&](float w, int layer, int at) {
        for (int n = 0; n < 8; ++n)
            for (int d = 0; d < 3; ++d) {
                if (layer >= from) force[at + corner[n] + d] -= w * g.strain[layer] * unit[3 * n + d];
                diagonal[at + corner[n] + d] += w * K[3 * n + d][3 * n + d];
            }
    });
    std::vector<float> r = force;
    std::fill(r.begin(), r.begin() + plane, 0.f);
    tbb::parallel_for(0, size, [&](int i) { diagonal[i] = i >= plane && diagonal[i] > 0.f ? 1.f / diagonal[i] : 0.f; });
    tbb::parallel_for(0, size, [&](int i) { p[i] = z[i] = diagonal[i] * r[i]; });
    double rz = dot(r, z);
    const double stop = 1e-5 * rz;
    for (int step = 0; step < 2000 && rz > stop; ++step) {
        apply(p, out);
        const float a = float(rz / dot(p, out));
        tbb::parallel_for(plane, size, [&](int i) {
            u[i] += a * p[i];
            r[i] -= a * out[i];
            z[i] = diagonal[i] * r[i];
        });
        const double next = dot(r, z);
        const float  b    = float(next / rz);
        rz                = next;
        tbb::parallel_for(plane, size, [&](int i) { p[i] = z[i] + b * p[i]; });
    }
    apply(u, out);
    for (size_t i = 0; i < pull.size(); ++i) pull[i] += force[3 * i + 2] - out[3 * i + 2];
}

void add_area(const ExPolygons &shapes, const Vec2d &origin, double cell, int nx, int ny, float share, float *cells)
{
    constexpr int                    rows = 4;
    std::vector<std::vector<double>> crossings(size_t(ny) * rows);
    const auto add_contour = [&](const Polygon &contour) {
        for (size_t i = 0; i < contour.size(); ++i) {
            Vec2d a = (unscale(contour.points[i]) - origin) / cell, b = (unscale(contour.points[(i + 1) % contour.size()]) - origin) / cell;
            if (a.y() > b.y()) std::swap(a, b);
            const int last = std::min(ny * rows, int(std::ceil(b.y() * rows - 0.5)));
            for (int row = std::max(0, int(std::ceil(a.y() * rows - 0.5))); row < last; ++row)
                crossings[row].emplace_back(a.x() + (b.x() - a.x()) * ((row + 0.5) / rows - a.y()) / (b.y() - a.y()));
        }
    };
    for (const ExPolygon &shape : shapes) {
        add_contour(shape.contour);
        for (const Polygon &hole : shape.holes) add_contour(hole);
    }
    for (size_t row = 0; row < crossings.size(); ++row) {
        std::vector<double> &x = crossings[row];
        std::sort(x.begin(), x.end());
        for (size_t i = 0; i + 1 < x.size(); i += 2)
            for (int c = std::max(0, int(x[i])); c < nx && c < x[i + 1]; ++c)
                cells[c + nx * (row / rows)] += float(std::max(0., std::min(x[i + 1], c + 1.) - std::max(x[i], double(c)))) * share / rows;
    }
}

} // namespace

Points lifting_edges(const PrintObject &object, double shrink_stress, double grip, bool always)
{
    constexpr double tallest = 40., cells = 25000.;
    const auto       layers = object.layers();
    const double     bottom = layers.front()->print_z - layers.front()->height;
    const double     height = std::min(layers.back()->print_z - bottom, tallest);
    BoundingBox      box;
    std::list<LoadedLayer> loaded;
    for (const Layer *layer : layers)
        if (layer->print_z - layer->height - bottom < height + EPSILON) {
            loaded.emplace_back(*layer, Layer::Slices);
            if (layer->print_z - bottom < height + EPSILON)
                box.merge(get_extents(layer->lslices));
        }
    if (!box.defined || height < 1.5)
        return {};

    const Vec2d  origin = unscale(box.min), size = unscale(box.max) - origin;
    const double wanted = std::clamp(std::cbrt(size.x() * size.y() * height / cells), 1., 4.);
    Grid         grid;
    grid.nz           = std::max(1, int(std::lround(height / wanted)));
    const double cell = height / grid.nz;
    grid.nx           = int(std::ceil(size.x() / cell));
    grid.ny           = int(std::ceil(size.y() / cell));
    const size_t plane = size_t(grid.nx) * grid.ny;
    grid.stiffness.assign(plane * grid.nz, 0.f);
    grid.strain.resize(grid.nz);
    for (int z = 0; z < grid.nz; ++z)
        grid.strain[z] = float(1. - 0.8 * std::exp(-(z + 0.5) * cell / 6.));

    tbb::parallel_for(0, grid.nz, [&](int z) {
        for (double part : { 0.25, 0.75 }) {
            const double at    = bottom + (z + part) * cell;
            const auto   layer = std::lower_bound(layers.begin(), layers.end(), at, [](const Layer *l, double v) { return l->print_z < v; });
            if (layer == layers.end()) continue;
            float *into = grid.stiffness.data() + plane * z;
            add_area((*layer)->lslices, origin, cell, grid.nx, grid.ny, 0.5f, into);
            for (const LayerRegion *region : (*layer)->regions()) {
                const double density = std::clamp(region->region().config().sparse_infill_density.value / 100., 0., 1.);
                add_area(to_expolygons(region->fill_surfaces.filter_by_types({ stInternal, stInternalVoid })), origin, cell, grid.nx, grid.ny,
                         float(-0.5 * (1. - std::pow(density, 1.3))), into);
            }
        }
    });
    for (float &w : grid.stiffness)
        if (w < 0.01f) w = 0.f;

    Element               stiffness;
    std::array<float, 24> load;
    brick(stiffness, load);
    std::vector<float> pull(size_t(grid.nx + 1) * (grid.ny + 1), 0.f), area(plane, 0.f), held(pull.size(), 0.f);
    double             step = 2., top = 0.;
    for (int from = 0, to; from < grid.nz; from = to, step *= 1.5) {
        top += step;
        to = std::clamp(int(std::lround(top / cell)), from + 1, grid.nz);
        add_pull(grid, stiffness, load, from, to, pull);
    }

    const ExPolygons &base = layers.front()->lslices;
    add_area(base, origin, cell, grid.nx, grid.ny, 1.f, area.data());
    for (int y = 0; y < grid.ny; ++y)
        for (int x = 0; x < grid.nx; ++x)
            for (int corner = 0; corner < 4; ++corner)
                held[x + (corner & 1) + size_t(grid.nx + 1) * (y + (corner >> 1))] += area[x + size_t(grid.nx) * y] / 4.f;

    const double reach     = std::max(5., 2. * cell) / cell;
    const auto   stress_at = [&](const Point &point) {
        const Vec2d at    = (unscale(point) - origin) / cell;
        double      force = 0., contact = 0.;
        for (int y = std::max(0, int(std::ceil(at.y() - reach))); y <= std::min(grid.ny, int(at.y() + reach)); ++y)
            for (int x = std::max(0, int(std::ceil(at.x() - reach))); x <= std::min(grid.nx, int(at.x() + reach)); ++x)
                if ((Vec2d(x, y) - at).squaredNorm() <= reach * reach) {
                    force += pull[x + size_t(grid.nx + 1) * y];
                    contact += held[x + size_t(grid.nx + 1) * y];
                }
        return force * shrink_stress / std::max(contact, 1. / (cell * cell));
    };
    Points              edge;
    std::vector<double> stress;
    for (const ExPolygon &island : base)
        for (const Point &point : island.contour.equally_spaced_points(scale_(1.))) {
            edge.emplace_back(point);
            stress.emplace_back(stress_at(point));
        }
    const double most = stress.empty() ? 0. : *std::max_element(stress.begin(), stress.end());
    if (always || most > grip)
        grip = std::min(grip, 0.5 * most);
    Points lifting;
    for (size_t i = 0; i < edge.size(); ++i)
        if (stress[i] > grip) lifting.emplace_back(edge[i]);
    return lifting;
}

} // namespace Slic3r
