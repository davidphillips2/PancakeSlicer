#include "BedSway.hpp"

#include "BoundingBox.hpp"
#include "ExPolygon.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <Eigen/Dense>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <list>
#include <map>
#include <numeric>
#include <utility>

namespace Slic3r {

namespace {

using Matrix = Eigen::MatrixXd;
using Area   = std::array<double, 25>;
using Node   = std::pair<int, int>;

constexpr size_t most_steps     = 12;
constexpr size_t too_many_nodes = 150;
constexpr double poisson        = 0.35;

struct Plastic
{
    Area                  firm{};
    Area                  heavy{};
    std::array<double, 5> firm_left{};
    std::array<double, 5> heavy_left{};
};

struct Cell
{
    std::array<double, 125> firm{};
    std::array<double, 125> heavy{};
};

struct Links
{
    std::vector<int> up;
    int add() { up.emplace_back(int(up.size())); return up.back(); }
    int find(int i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; }
    void join(int a, int b) { up[find(a)] = find(b); }
};

struct Grid
{
    Vec2d corner;
    Vec2d cell;
    int   nx, ny;
    int   node(int cell_id, int k) const { return (2 * (cell_id / ny) + k / 3) * (2 * ny + 1) + 2 * (cell_id % ny) + k % 3; }
};

struct Slab
{
    size_t                    first, last;
    double                    bottom, height;
    std::map<Node, Cell>      cells;
    std::vector<std::pair<int, Vec2d>> tips;
};

const std::array<std::array<double, 3>, 3> shape = { { { 0., -0.5, 0.5 }, { 1., 0., -1. }, { 0., 0.5, 0.5 } } };

double shape_at(int k, double x) { return shape[k][0] + x * (shape[k][1] + x * shape[k][2]); }

using Products = std::array<std::array<std::array<double, 5>, 9>, 4>;

Products shape_products()
{
    Products out{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const std::array<double, 3> di = { shape[i][1], 2. * shape[i][2], 0. }, dj = { shape[j][1], 2. * shape[j][2], 0. };
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b) {
                    out[0][3 * i + j][a + b] += shape[i][a] * shape[j][b];
                    out[1][3 * i + j][a + b] += shape[i][a] * dj[b];
                    out[2][3 * i + j][a + b] += di[a] * shape[j][b];
                    out[3][3 * i + j][a + b] += di[a] * dj[b];
                }
        }
    return out;
}

std::array<double, 5> powers(double x) { return { 1., x, x * x, x * x * x, x * x * x * x }; }

std::array<double, 5> power_integrals(double from, double to)
{
    std::array<double, 5> out;
    double a = from, b = to;
    for (int k = 0; k < 5; ++k, a *= from, b *= to)
        out[k] = (b - a) / (k + 1);
    return out;
}

void add_outline(const Polygon &outline, const Grid &grid, double firm, double heavy, std::map<int, Plastic> &area)
{
    static const double gauss_x[5] = { -0.9061798459386640, -0.5384693101056831, 0., 0.5384693101056831, 0.9061798459386640 };
    static const double gauss_w[5] = { 0.2369268850561891, 0.4786286704993665, 0.5688888888888889, 0.4786286704993665, 0.2369268850561891 };
    std::vector<double> cuts;
    for (size_t i = 0; i < outline.points.size(); ++i) {
        const Vec2d a = (unscale(outline.points[i]) - grid.corner).cwiseQuotient(grid.cell);
        const Vec2d b = (unscale(outline.points[(i + 1) % outline.points.size()]) - grid.corner).cwiseQuotient(grid.cell);
        const Vec2d d = b - a;
        if (d.y() == 0.)
            continue;
        cuts = { 0., 1. };
        for (int axis = 0; axis < 2; ++axis)
            if (d[axis] != 0.)
                for (int line = int(std::ceil(std::min(a[axis], b[axis]))); line <= std::max(a[axis], b[axis]); ++line)
                    if (const double t = (line - a[axis]) / d[axis]; t > 0. && t < 1.)
                        cuts.emplace_back(t);
        std::sort(cuts.begin(), cuts.end());
        for (size_t k = 1; k < cuts.size(); ++k) {
            const double from = cuts[k - 1], to = cuts[k];
            if (to - from < 1e-12)
                continue;
            const Vec2d  middle = a + 0.5 * (from + to) * d;
            const int    column = std::clamp(int(middle.x()), 0, grid.nx - 1), row = std::clamp(int(middle.y()), 0, grid.ny - 1);
            Plastic     &target = area[column * grid.ny + row];
            for (int g = 0; g < 5; ++g) {
                const Vec2d  p      = a + (0.5 * (from + to) + 0.5 * (to - from) * gauss_x[g]) * d;
                const double weight = gauss_w[g] * 0.5 * (to - from) * d.y() * 2.;
                const auto   py     = powers(2. * (p.y() - row) - 1.);
                const auto   px     = power_integrals(-1., 2. * (p.x() - column) - 1.);
                for (int n = 0; n < 5; ++n) {
                    for (int m = 0; m < 5; ++m) {
                        target.firm[5 * m + n] += firm * weight * px[m] * py[n];
                        target.heavy[5 * m + n] += heavy * weight * px[m] * py[n];
                    }
                    target.firm_left[n] += firm * weight * py[n];
                    target.heavy_left[n] += heavy * weight * py[n];
                }
            }
        }
    }
}

void add_area(const ExPolygon &island, const Grid &grid, double firm, double heavy, std::map<int, Plastic> &area)
{
    add_outline(island.contour, grid, firm, heavy, area);
    for (const Polygon &hole : island.holes)
        add_outline(hole, grid, firm, heavy, area);
}

void spread_left(const Grid &grid, std::map<int, Plastic> &area)
{
    const auto full = power_integrals(-1., 1.);
    for (int row = 0; row < grid.ny; ++row) {
        std::array<double, 5> firm{}, heavy{};
        for (int column = grid.nx - 1; column >= 0; --column) {
            const bool open = std::abs(firm[0]) > 1e-9 || std::abs(heavy[0]) > 1e-9;
            auto       cell = area.find(column * grid.ny + row);
            if (cell == area.end() && !open)
                continue;
            Plastic &here = cell == area.end() ? area[column * grid.ny + row] : cell->second;
            for (int n = 0; n < 5; ++n) {
                for (int m = 0; m < 5; ++m) {
                    here.firm[5 * m + n] += full[m] * firm[n];
                    here.heavy[5 * m + n] += full[m] * heavy[n];
                }
                firm[n] += here.firm_left[n];
                heavy[n] += here.heavy_left[n];
            }
        }
    }
}

struct Brick
{
    Eigen::Matrix<double, 81, 81> stiffness;
    Eigen::Matrix<double, 27, 1>  volume;
};

Brick make_brick(const Cell &cell, const Vec3d &size, double E, const Products &products)
{
    const double lambda = E * poisson / ((1. + poisson) * (1. - 2. * poisson)), mu = 0.5 * E / (1. + poisson), eighth = size.x() * size.y() * size.z() / 8.;
    Eigen::Matrix<double, 27, 27> grad[3][3];
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b) {
            const auto &X = products[2 * (a == 0) + (b == 0)], &Y = products[2 * (a == 1) + (b == 1)], &Z = products[2 * (a == 2) + (b == 2)];
            const double scale = eighth * (2. / size[a]) * (2. / size[b]);
            double by_x[9][25] = {}, by_y[9][9][5] = {};
            for (int i = 0; i < 9; ++i)
                for (int r = 0; r < 5; ++r)
                    if (X[i][r] != 0.)
                        for (int s = 0; s < 25; ++s)
                            by_x[i][s] += X[i][r] * cell.firm[25 * r + s];
            for (int i = 0; i < 9; ++i)
                for (int j = 0; j < 9; ++j)
                    for (int r = 0; r < 5; ++r)
                        for (int s = 0; s < 5; ++s)
                            by_y[i][j][s] += Y[j][r] * by_x[i][5 * r + s];
            for (int i = 0; i < 9; ++i)
                for (int j = 0; j < 9; ++j)
                    for (int k = 0; k < 9; ++k) {
                        double sum = 0.;
                        for (int s = 0; s < 5; ++s)
                            sum += Z[k][s] * by_y[i][j][s];
                        grad[a][b](9 * (k / 3) + 3 * (i / 3) + j / 3, 9 * (k % 3) + 3 * (i % 3) + j % 3) = scale * sum;
                    }
        }
    Brick out;
    const Eigen::Matrix<double, 27, 27> trace = grad[0][0] + grad[1][1] + grad[2][2];
    for (int i = 0; i < 27; ++i)
        for (int j = 0; j < 27; ++j)
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    out.stiffness(3 * i + a, 3 * j + b) = lambda * grad[a][b](i, j) + mu * grad[b][a](i, j) + (a == b ? mu * trace(i, j) : 0.);
    for (int i = 0; i < 27; ++i) {
        double sum = 0.;
        for (int r = 0; r < 3; ++r)
            for (int s = 0; s < 3; ++s)
                for (int t = 0; t < 3; ++t)
                    sum += shape[(i % 9) / 3][r] * shape[i % 3][s] * shape[i / 9][t] * cell.heavy[25 * r + 5 * s + t];
        out.volume(i) = eighth * sum;
    }
    return out;
}

std::vector<std::vector<int>> name_islands(const PrintObject &object, const std::vector<Slab> &slabs, Links &bodies, std::vector<std::pair<int, int>> &between)
{
    const size_t                                  count = object.layers().size();
    std::vector<std::vector<int>>                 names;
    std::vector<std::vector<BoundingBox>>         boxes(count);
    std::vector<std::vector<std::pair<int, int>>> touching(count);
    tbb::parallel_for(size_t(0), count, [&](size_t k) {
        for (const ExPolygon &island : object.layers()[k]->lslices)
            boxes[k].emplace_back(get_extents(island));
    });
    tbb::parallel_for(size_t(1), count, [&](size_t k) {
        const ExPolygons &here = object.layers()[k]->lslices, &below = object.layers()[k - 1]->lslices;
        for (size_t i = 0; i < here.size(); ++i)
            for (size_t j = 0; j < below.size(); ++j)
                if (boxes[k][i].overlap(boxes[k - 1][j]) && ((here.size() == 1 && below.size() == 1) || here[i].overlaps(below[j])))
                    touching[k].emplace_back(int(i), int(j));
    });
    size_t slab = 0;
    for (size_t k = 0; k < count; ++k) {
        const bool fresh = k == slabs[slab].last + 1;
        slab += fresh;
        std::vector<int> &here = names.emplace_back();
        for (size_t i = 0; i < boxes[k].size(); ++i)
            here.emplace_back(bodies.add());
        for (const auto &[i, j] : touching[k])
            if (fresh)
                between.emplace_back(here[i], names[k - 1][j]);
            else
                bodies.join(here[i], names[k - 1][j]);
    }
    return names;
}

void fill_slab(const PrintObject &object, const Grid &grid, const std::vector<std::vector<int>> &names, Slab &slab, size_t every)
{
    slab.cells.clear();
    slab.tips.clear();
    for (size_t k = slab.first; k <= slab.last; k += every) {
        const Layer &layer = *object.layers()[k];
        std::map<int, std::map<int, Plastic>> areas;
        for (size_t i = 0; i < layer.lslices.size(); ++i)
            add_area(layer.lslices[i], grid, 1., 1., areas[names[k][i]]);
        for (const LayerRegion *region : layer.regions()) {
            const double density = std::clamp(0.01 * region->region().config().sparse_infill_density.value, 0., 1.);
            for (const Surface &surface : region->fill_surfaces.surfaces)
                if ((surface.surface_type == stInternal || surface.surface_type == stInternalVoid) && !surface.expolygon.contour.points.empty())
                    for (size_t i = 0; i < layer.lslices.size(); ++i)
                        if (layer.lslices.size() == 1 || layer.lslices[i].contains(surface.expolygon.contour.points.front())) {
                            const double filled = surface.surface_type == stInternalVoid ? 0. : density;
                            add_area(surface.expolygon, grid, std::pow(filled, 1.5) - 1., filled - 1., areas[names[k][i]]);
                            break;
                        }
        }
        for (auto &[body, cells] : areas)
            spread_left(grid, cells);
        const auto rise = power_integrals(2. * (layer.bottom_z() - slab.bottom) / slab.height - 1., 2. * (layer.print_z - slab.bottom) / slab.height - 1.);
        for (const auto &[body, cells] : areas)
            for (const auto &[cell, area] : cells) {
                if (area.firm[0] < 1e-6 || area.heavy[0] < 1e-6)
                    continue;
                Cell &sum = slab.cells[Node(body, cell)];
                for (int s = 0; s < 25; ++s)
                    for (int t = 0; t < 5; ++t) {
                        sum.firm[5 * s + t] += area.firm[s] * rise[t];
                        sum.heavy[5 * s + t] += area.heavy[s] * rise[t];
                    }
                if (k == slab.last)
                    slab.tips.emplace_back(body, grid.corner + Vec2d((cell / grid.ny + 0.5 + 0.5 * area.heavy[5] / area.heavy[0]) * grid.cell.x(),
                                                                     (cell % grid.ny + 0.5 + 0.5 * area.heavy[1] / area.heavy[0]) * grid.cell.y()));
            }
    }
}

BedSway solve(const PrintObject &object, double stiffness, double density, size_t most_nodes, std::vector<Slab> &slabs,
              const std::vector<std::vector<int>> &names, const std::vector<std::pair<int, int>> &between, const Links &bodies, const BoundingBoxf &box);

} // namespace

double stiffness_of_filament(const std::string &type)
{
    static const std::pair<const char *, double> known[] = { { "TPU", 50. }, { "PLA", 2400. }, { "PETG", 1700. }, { "PCTG", 1600. }, { "ABS", 1900. },
                                                             { "ASA", 1900. }, { "PC", 2000. }, { "PA", 1300. }, { "PP", 900. } };
    for (const auto &[name, stiffness] : known)
        if (type.rfind(name, 0) == 0)
            return stiffness;
    return 1700.;
}

BedSway bed_sway(const PrintObject &object, double stiffness, double density)
{
    const auto &layers = object.layers();
    if (layers.size() < 2)
        return {};
    std::list<LoadedLayer> loaded;
    for (const Layer *layer : layers)
        loaded.emplace_back(*layer, Layer::Slices);

    BoundingBoxf box;
    for (const Layer *layer : layers)
        for (const ExPolygon &island : layer->lslices)
            for (const Point &p : island.contour.points)
                box.merge(unscale(p));
    if (!box.defined)
        return {};
    const double floor  = layers.front()->bottom_z(), tall = layers.back()->print_z - floor;

    std::vector<std::pair<double, size_t>> steps;
    double                                 area_below = 0.;
    for (size_t k = 0; k < layers.size(); ++k) {
        double area = 0.;
        for (const ExPolygon &island : layers[k]->lslices)
            area += island.area();
        if (const double change = std::abs(area - area_below) / std::max(1., std::max(area, area_below)); k > 0 && change > 0.2)
            steps.emplace_back(change, k);
        area_below = area;
    }
    std::sort(steps.rbegin(), steps.rend());
    steps.resize(std::min(steps.size(), most_steps));

    const double      height = tall / std::clamp(int(tall / 7.), 6, 20);
    std::vector<Slab> slabs;
    for (size_t k = 0; k < layers.size(); ++k) {
        if (slabs.empty() || layers[k]->print_z - slabs.back().bottom > height + 1e-6 ||
            std::any_of(steps.begin(), steps.end(), [k](const auto &step) { return step.second == k; }))
            slabs.push_back(Slab{ k, k, layers[k]->bottom_z(), 0. });
        slabs.back().last   = k;
        slabs.back().height = layers[k]->print_z - slabs.back().bottom;
    }

    Links                            bodies;
    std::vector<std::pair<int, int>> between;
    std::vector<std::vector<int>>    names = name_islands(object, slabs, bodies, between);
    for (auto &layer : names)
        for (int &name : layer)
            name = bodies.find(name);
    for (auto &[a, b] : between) {
        a = bodies.find(a);
        b = bodies.find(b);
    }

    BedSway out = solve(object, stiffness, density, 36, slabs, names, between, bodies, box);
    if (!out.lean.empty() && *std::max_element(out.lean.begin(), out.lean.end()) > 1e-6)
        out = solve(object, stiffness, density, 110, slabs, names, between, bodies, box);
    return out;
}

namespace {

BedSway solve(const PrintObject &object, double stiffness, double density, size_t most_nodes, std::vector<Slab> &slabs,
              const std::vector<std::vector<int>> &names, const std::vector<std::pair<int, int>> &between, const Links &bodies, const BoundingBoxf &box)
{
    BedSway      out;
    const auto  &layers = object.layers();
    const double floor  = layers.front()->bottom_z();
    out.lean.assign(layers.size(), 0.f);

    Grid grid;
    for (double size = std::max(5., std::max(box.size().x(), box.size().y()) / 18.);; size *= 1.3) {
        grid.nx     = std::max(1, int(std::ceil(box.size().x() / size)));
        grid.ny     = std::max(1, int(std::ceil(box.size().y() / size)));
        grid.corner = box.min - Vec2d(0.01, 0.01);
        grid.cell   = Vec2d((box.size().x() + 0.02) / grid.nx, (box.size().y() + 0.02) / grid.ny);
        tbb::parallel_for(size_t(0), slabs.size(), [&](size_t i) {
            fill_slab(object, grid, names, slabs[i], 1 + (slabs[i].last - slabs[i].first) / 3);
        });
        size_t most = 0;
        for (const Slab &slab : slabs) {
            std::vector<Node> nodes;
            for (const auto &[key, cell] : slab.cells)
                for (int k = 0; k < 9; ++k)
                    nodes.emplace_back(key.first, grid.node(key.second, k));
            std::sort(nodes.begin(), nodes.end());
            most = std::max(most, size_t(std::unique(nodes.begin(), nodes.end()) - nodes.begin()));
        }
        if (most <= most_nodes)
            break;
        if (grid.nx == 1 && grid.ny == 1) {
            if (most > too_many_nodes)
                return {};
            break;
        }
    }
    tbb::parallel_for(size_t(0), slabs.size(), [&](size_t i) { fill_slab(object, grid, names, slabs[i], 1); });

    const Products          products = shape_products();
    Links                   ground   = bodies;
    const int               bed      = ground.add();
    std::map<Node, int>     front;
    Matrix                  front_stiffness(0, 0), front_load(0, 2);
    double                  last = 0., last_z = floor;
    for (int name : names.front())
        ground.join(name, bed);

    std::map<int, std::vector<int>> below;
    for (const auto &[a, b] : between)
        below[a].emplace_back(b);

    for (const Slab &slab : slabs) {
        Links               merged;
        std::map<Node, int> feet, tops, waists;
        for (const auto &[node, id] : front)
            merged.add();
        const bool first = slab.first == 0;
        for (const auto &[key, cell] : slab.cells)
            for (int k = 0; k < 9; ++k) {
                const Node node(key.first, grid.node(key.second, k));
                if (feet.count(node))
                    continue;
                const int id = feet[node] = merged.add();
                if (auto it = below.find(key.first); it != below.end())
                    for (int b : it->second)
                        if (auto old = front.find(Node(b, node.second)); old != front.end())
                            merged.join(id, old->second);
                tops.emplace(node, int(tops.size()));
                waists.emplace(node, int(waists.size()));
            }
        for (const auto &[node, id] : feet)
            if (auto it = below.find(node.first); it != below.end())
                for (int b : it->second)
                    ground.join(node.first, b);

        std::vector<int> place(merged.up.size(), -1);
        int              count = 0;
        if (!first)
            for (size_t i = 0; i < merged.up.size(); ++i)
                if (int root = merged.find(int(i)); place[root] < 0)
                    place[root] = count++;
        const int inner = 3 * (count + int(waists.size())), outer = 3 * int(tops.size());
        Matrix    A = Matrix::Zero(inner, inner), B = Matrix::Zero(inner, outer), C = Matrix::Zero(outer, outer), F = Matrix::Zero(inner, 2), G = Matrix::Zero(outer, 2);
        std::vector<int> home(front.size());
        for (const auto &[node, id] : front)
            home[id] = 3 * place[merged.find(id)];
        for (size_t i = 0; i < home.size(); ++i) {
            F.block<3, 2>(home[i], 0) += front_load.block<3, 2>(3 * i, 0);
            for (size_t j = 0; j < home.size(); ++j)
                A.block<3, 3>(home[i], home[j]) += front_stiffness.block<3, 3>(3 * i, 3 * j);
        }
        for (const auto &[key, cell] : slab.cells) {
            const Brick brick = make_brick(cell, Vec3d(grid.cell.x(), grid.cell.y(), slab.height), stiffness, products);
            int         at[27];
            for (int k = 0; k < 9; ++k) {
                const Node node(key.first, grid.node(key.second, k));
                at[k]      = first ? -1 : 3 * place[merged.find(feet[node])];
                at[9 + k]  = 3 * (count + waists[node]);
                at[18 + k] = 3 * tops[node];
            }
            for (int i = 0; i < 27; ++i) {
                if (at[i] < 0)
                    continue;
                const double weight = brick.volume(i) * density;
                (i < 18 ? F : G)(at[i], 0) += weight;
                (i < 18 ? F : G)(at[i] + 1, 1) += weight;
                for (int j = 0; j < 27; ++j)
                    if (at[j] >= 0 && !(i >= 18 && j < 18))
                        (i >= 18 ? C : j >= 18 ? B : A).block<3, 3>(at[i], at[j]) += brick.stiffness.block<3, 3>(3 * i, 3 * j);
            }
        }
        A.diagonal().array() += 1e-10 * stiffness;
        C.diagonal().array() += 1e-10 * stiffness;

        const Eigen::LLT<Matrix> solver(A);
        if (solver.info() != Eigen::Success)
            return BedSway{};
        Matrix sides(inner, outer + 2);
        sides << B, F;
        solver.matrixL().solveInPlace(sides);
        front_stiffness = C - sides.leftCols(outer).transpose() * sides.leftCols(outer);
        front_load      = G - sides.leftCols(outer).transpose() * sides.rightCols(2);
        front           = tops;

        const Matrix          moved = Eigen::LLT<Matrix>(front_stiffness).solve(front_load);
        std::array<double, 12> along{};
        for (const auto &[body, tip] : slab.tips) {
            if (ground.find(body) != ground.find(bed))
                continue;
            const Vec2d  at     = (tip - grid.corner).cwiseQuotient(grid.cell);
            const int    column = std::clamp(int(at.x()), 0, grid.nx - 1), row = std::clamp(int(at.y()), 0, grid.ny - 1);
            Vec2d shift[2] = { Vec2d::Zero(), Vec2d::Zero() };
            for (int push = 0; push < 2; ++push)
                for (int k = 0; k < 9; ++k)
                    if (auto it = front.find(Node(body, grid.node(column * grid.ny + row, k))); it != front.end())
                        shift[push] += shape_at(k / 3, 2. * (at.x() - column) - 1.) * shape_at(k % 3, 2. * (at.y() - row) - 1.) *
                                       Vec2d(moved(3 * it->second, push), moved(3 * it->second + 1, push));
            for (size_t i = 0; i < along.size(); ++i)
                along[i] = std::max(along[i], (std::sin(i * PI / 12.) * shift[0] + std::cos(i * PI / 12.) * shift[1]).norm());
        }
        const double top = slab.bottom + slab.height, now = along[0];
        for (size_t k = slab.first; k <= slab.last; ++k) {
            const double part = (layers[k]->print_z - last_z) / (top - last_z);
            out.lean[k]       = float(std::pow((1. - part) * std::pow(last, 0.25) + part * std::pow(now, 0.25), 4.));
        }
        if (now >= *std::max_element(out.lean.begin(), out.lean.begin() + slab.first + 1)) {
            const int best = int(std::min_element(along.begin(), along.end()) - along.begin());
            out.turn       = 4. * along[best] < now ? 15 * (best > 6 ? best - 12 : best) : 0;
        }
        last   = now;
        last_z = top;
    }
    return out;
}

} // namespace

} // namespace Slic3r
