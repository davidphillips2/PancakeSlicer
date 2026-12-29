#include "FlexFill.hpp"

#include "BoundingBox.hpp"
#include "ClipperUtils.hpp"
#include "Exception.hpp"
#include "ExPolygon.hpp"
#include "Fill/FillGyroid.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Model.hpp"
#include "Nonplanar/StressField.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "TriangleMesh.hpp"
#include "TriangleMeshSlicer.hpp"
#include "WallStrips.hpp"
#include "libslic3r.h"

#include <boost/log/trivial.hpp>
#include <nlohmann/json.hpp>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <tuple>
#include <utility>

namespace Slic3r {

namespace {

constexpr double WantedCells   = 16000.;
constexpr double MostCells     = 2e6;
constexpr double FinestCell    = 0.8;
constexpr double Blur          = 2.;
constexpr double GradeLength   = 8.;
constexpr double PeakShare     = 0.05;
constexpr double CalmShare     = 0.1;
constexpr float  MostCalm      = 0.5f;
constexpr float  KnownContrast = 1.5f;
constexpr double LineTolerance = 0.015;
constexpr float  RimWeight     = 0.05f;
constexpr int    WaveSteps     = 12;
constexpr int    Rows          = 4;
constexpr double StripFloor    = 0.12;
constexpr double StripTop      = 0.5;
constexpr int    SpreadRounds  = 3;
constexpr double ShellWidth    = 1.125;
constexpr int    PreviewCuts   = 40;

struct Sheet
{
    const ExPolygons *outline;
    double            bottom;
    double            top;
};

struct Task
{
    std::vector<Sheet>    sheets;
    Transform3d           place;
    Matrix3d              turn;
    BoundingBoxf3         box;
    AdaptiveStressSource  source;
    std::string           loads;
    std::string           file;
    std::function<void()> check;
};

struct Part
{
    FlexGrid           grid;
    Vec3d              corner;
    std::vector<float> stress;
    std::vector<float> level;
    FlexSamples        samples;
    bool               known;
};

template<class F> void each(int count, const F &use)
{
    tbb::parallel_for(tbb::blocked_range<int>(0, count), [&use](const tbb::blocked_range<int> &range) {
        for (int i = range.begin(); i < range.end(); ++i)
            use(i);
    });
}

void cover(const ExPolygons &outline, const Vec2d &corner, double cell, int nx, int ny, float height, float *out)
{
    std::vector<std::vector<double>> cuts(size_t(ny) * Rows);
    for (const ExPolygon &island : outline)
        for (const Line &line : island.lines()) {
            Vec2d a = (unscale(line.a) - corner) / cell, b = (unscale(line.b) - corner) / cell;
            if (a.y() > b.y())
                std::swap(a, b);
            for (int r = std::max(0, int(std::ceil(a.y() * Rows - 0.5))); r < ny * Rows && (r + 0.5) / Rows < b.y(); ++r)
                cuts[size_t(r)].push_back(a.x() + (b.x() - a.x()) * ((r + 0.5) / Rows - a.y()) / (b.y() - a.y()));
        }
    for (size_t r = 0; r < cuts.size(); ++r) {
        std::sort(cuts[r].begin(), cuts[r].end());
        for (size_t i = 0; i + 1 < cuts[r].size(); i += 2) {
            const double from = std::max(0., cuts[r][i]), to = std::min(double(nx), cuts[r][i + 1]);
            for (int x = int(from); x < nx && x < to; ++x)
                out[r / Rows * size_t(nx) + size_t(x)] += height * float((std::min(to, x + 1.) - std::max(from, double(x))) / Rows);
        }
    }
}

Part voxels_of(const Task &task, double cell)
{
    Part        out;
    const Vec3d size = task.box.size();
    out.grid.cell    = cell;
    for (int d = 0; d < 3; ++d)
        out.grid.size[d] = std::max(1, int(std::ceil(size[d] / cell - 1e-6))) + 2;
    out.corner   = task.box.center() - 0.5 * cell * Vec3d(out.grid.size[0], out.grid.size[1], out.grid.size[2]);
    out.corner.z() = task.box.min.z() - cell;
    out.grid.plastic.assign(out.grid.cells(), 0.f);
    each(out.grid.size[2], [&](int z) {
        const double low = out.corner.z() + z * cell, high = low + cell;
        float       *at  = out.grid.plastic.data() + out.grid.index(0, 0, z);
        for (const Sheet &s : task.sheets)
            if (const double part = std::min(high, s.top) - std::max(low, s.bottom); part > 0.)
                cover(*s.outline, out.corner.head<2>(), cell, out.grid.size[0], out.grid.size[1], float(part / cell), at);
        for (int i = 0; i < out.grid.size[0] * out.grid.size[1]; ++i)
            at[i] = std::min(at[i], 1.f);
    });
    return out;
}

double cell_for(double volume, const Vec3d &size)
{
    return std::max({ FinestCell, std::cbrt(volume / WantedCells), std::cbrt(size.x() * size.y() * size.z() / MostCells) });
}

std::vector<size_t> cells_near(const nlohmann::json &region, const Part &part, const Transform3d &place, double scale)
{
    const FlexGrid     &grid  = part.grid;
    const double        reach = std::max(scale * region.value("radius", 0.), 0.87 * grid.cell);
    std::vector<size_t> out;
    size_t              nearest = grid.cells();
    double              best    = std::numeric_limits<double>::max();
    std::vector<Vec3d>  points;
    for (const nlohmann::json &p : region.at("points"))
        points.emplace_back((place * Vec3d(p.at(0).get<double>(), p.at(1).get<double>(), p.at(2).get<double>()) - part.corner) / grid.cell - Vec3d(0.5, 0.5, 0.5));
    for (int z = 0; z < grid.size[2]; ++z)
        for (int y = 0; y < grid.size[1]; ++y)
            for (int x = 0; x < grid.size[0]; ++x) {
                const size_t i = grid.index(x, y, z);
                if (grid.plastic[i] < LeastPlastic)
                    continue;
                double away = std::numeric_limits<double>::max();
                for (const Vec3d &p : points)
                    away = std::min(away, (p - Vec3d(x, y, z)).squaredNorm());
                if (away <= sqr(reach / grid.cell))
                    out.emplace_back(i);
                if (away < best)
                    best = away, nearest = i;
            }
    if (out.empty() && nearest < grid.cells())
        out.emplace_back(nearest);
    return out;
}

FlexLoads read_loads(const Task &task, const Part &part)
{
    FlexLoads out;
    if (task.source != AdaptiveStressSource::Loads || task.loads.empty())
        return out;
    const nlohmann::json json   = nlohmann::json::parse(task.loads);
    const Matrix3d       linear = task.place.linear();
    const double         scale  = std::cbrt(std::abs(linear.determinant()));
    for (const nlohmann::json &region : json.value("anchors", nlohmann::json::array())) {
        const std::vector<size_t> cells = cells_near(region, part, task.place, scale);
        out.held.insert(out.held.end(), cells.begin(), cells.end());
    }
    for (const nlohmann::json &region : json.value("loads", nlohmann::json::array())) {
        const nlohmann::json &f     = region.at("force");
        const Vec3d           force = linear * Vec3d(f.at(0).get<double>(), f.at(1).get<double>(), f.at(2).get<double>()) / scale;
        std::vector<size_t>   cells = cells_near(region, part, task.place, scale);
        if (!cells.empty() && force.allFinite() && force.norm() > 0.)
            out.pushed.push_back({ std::move(cells), force.cast<float>() });
    }
    return out;
}

template<class F> void each_line(const FlexGrid &grid, int axis, const F &use)
{
    const size_t stride[3] = { 1, size_t(grid.size[0]), size_t(grid.size[0]) * size_t(grid.size[1]) };
    const int    u = axis == 0 ? 1 : 0, v = axis == 2 ? 1 : 2;
    each(grid.size[v], [&](int j) {
        for (int i = 0; i < grid.size[u]; ++i)
            use(size_t(i) * stride[u] + size_t(j) * stride[v], stride[axis], grid.size[axis]);
    });
}

void blur(const FlexGrid &grid, std::vector<float> &field)
{
    const int passes = std::max(1, int(std::lround(2. * sqr(Blur / grid.cell))));
    for (int pass = 0; pass < passes; ++pass)
        for (int axis = 0; axis < 3; ++axis)
            each_line(grid, axis, [&field](size_t at, size_t stride, int count) {
                float before = 0.f, now = field[at];
                for (int i = 0; i < count; ++i, at += stride) {
                    const float after = i + 1 < count ? field[at + stride] : 0.f;
                    field[at]         = 0.25f * before + 0.5f * now + 0.25f * after;
                    before            = now;
                    now               = after;
                }
            });
}

Part solve_part(const Task &task, double cell, bool tensors)
{
    Part out = voxels_of(task, cell);
    task.check();
    const FlexLoads    loads  = read_loads(task, out);
    const bool         file   = task.source == AdaptiveStressSource::File, known = file || !loads.pushed.empty();
    out.known                 = known;
    std::vector<float> stress = file ? Nonplanar::sample_stress(task.file, task.turn, task.box, out.corner, out.grid.cell, out.grid.size) :
                                       flex_stress(out.grid, loads, task.check, tensors ? &out.samples : nullptr);
    if (file && tensors)
        out.samples = Nonplanar::stress_tensors(task.file, task.turn, task.box);
    std::vector<float>  weight(out.grid.cells(), 0.f);
    std::vector<size_t> cells;
    for (size_t i = 0; i < weight.size(); ++i)
        if (out.grid.plastic[i] >= LeastPlastic) {
            weight[i] = out.grid.plastic[i];
            cells.emplace_back(i);
        } else
            stress[i] = 0.f;
    for (size_t i : cells)
        stress[i] *= weight[i];
    blur(out.grid, stress);
    blur(out.grid, weight);
    for (size_t i : cells)
        stress[i] /= weight[i];
    const float top = stress_above(out.grid, stress, cells, PeakShare);
    if (!(top > 0.f))
        throw RuntimeError("no stress was found");
    out.level.assign(stress.size(), 0.f);
    const float calm = known ? std::min(stress_above(out.grid, stress, cells, 1. - CalmShare), MostCalm * top) : 0.f;
    for (size_t i : cells)
        out.level[i] = std::pow(std::clamp((stress[i] - calm) / (top - calm), 0.f, 1.f), known ? KnownContrast : 1.f);
    for (float &v : stress)
        v = std::min(1.f, v / top);
    out.stress = std::move(stress);
    return out;
}

std::vector<float> densities(const Part &part, double low, double high)
{
    const FlexGrid    &grid = part.grid;
    const float        keep = float(std::exp(-grid.cell / GradeLength));
    std::vector<float> out(part.level.size(), 0.f);
    for (size_t i = 0; i < out.size(); ++i)
        if (grid.plastic[i] >= LeastPlastic)
            out[i] = float(low + (high - low) * part.level[i]);
    for (int pass = 0; pass < 2; ++pass)
        for (int axis = 0; axis < 3; ++axis)
            each_line(grid, axis, [&](size_t at, size_t stride, int count) {
                for (int i = 1; i < count; ++i)
                    if (float &v = out[at + size_t(i) * stride]; v > 0.f)
                        v = std::max(v, keep * out[at + size_t(i - 1) * stride]);
                for (int i = count - 2; i >= 0; --i)
                    if (float &v = out[at + size_t(i) * stride]; v > 0.f)
                        v = std::max(v, keep * out[at + size_t(i + 1) * stride]);
            });
    return out;
}

std::vector<float> strip_field(const Part &part)
{
    const FlexGrid    &grid  = part.grid;
    std::vector<float> level = densities(part, StripFloor, StripTop);
    std::vector<char>  known(level.size());
    for (size_t i = 0; i < level.size(); ++i) {
        known[i] = level[i] > 0.f;
        level[i] = known[i] ? float((level[i] - StripFloor) / (StripTop - StripFloor)) : 0.f;
    }
    const size_t stride[3] = { 1, size_t(grid.size[0]), size_t(grid.size[0]) * size_t(grid.size[1]) };
    for (int round = 0; round < SpreadRounds; ++round) {
        std::vector<float> next = level;
        std::vector<char>  then = known;
        each(grid.size[2], [&](int z) {
            for (int y = 0; y < grid.size[1]; ++y)
                for (int x = 0; x < grid.size[0]; ++x) {
                    const size_t i = grid.index(x, y, z);
                    if (known[i])
                        continue;
                    const std::array<int, 3> at{ x, y, z };
                    float                    sum = 0.f, count = 0.f;
                    for (int d = 0; d < 3; ++d) {
                        if (at[size_t(d)] > 0 && known[i - stride[d]])
                            sum += level[i - stride[d]], count += 1.f;
                        if (at[size_t(d)] + 1 < grid.size[size_t(d)] && known[i + stride[d]])
                            sum += level[i + stride[d]], count += 1.f;
                    }
                    if (count > 0.f)
                        next[i] = sum / count, then[i] = 1;
                }
        });
        level.swap(next);
        known.swap(then);
    }
    return level;
}

inline float wave(float turns)
{
    constexpr float Whole = 12582912.f;
    const float     t     = turns - ((turns + Whole) - Whole);
    const float     y     = 8.f * t * (1.f - 2.f * std::abs(t));
    return y * (0.775f + 0.225f * std::abs(y));
}

std::array<float, 3> spline(float t) { return { 0.5f * sqr(0.5f - t), 0.75f - t * t, 0.5f * sqr(0.5f + t) }; }

template<class R, class P> Polylines contours(int w, int h, const R &read, const P &place)
{
    struct Cut
    {
        Point              at;
        std::array<int, 2> next{ -1, -1 };
    };
    std::vector<Cut>   cuts;
    std::vector<float> below(static_cast<size_t>(w)), above(below.size());
    std::vector<int>   floor(below.size(), -1), roof(below.size(), -1);
    const auto         cut = [&](float a, float b, int x, int y, bool up) {
        if (std::isnan(a + b) || (a > 0.f) == (b > 0.f))
            return -1;
        const float t = a / (a - b);
        cuts.push_back({ place(float(x) + (up ? 0.f : t), float(y) + (up ? t : 0.f)) });
        return int(cuts.size()) - 1;
    };
    const auto join = [&cuts](int a, int b) {
        cuts[size_t(a)].next[cuts[size_t(a)].next[0] >= 0] = b;
        cuts[size_t(b)].next[cuts[size_t(b)].next[0] >= 0] = a;
    };
    for (int y = 0; y < h; ++y) {
        below.swap(above);
        floor.swap(roof);
        read(y, above);
        for (int x = 0; x + 1 < w; ++x)
            roof[size_t(x)] = cut(above[size_t(x)], above[size_t(x + 1)], x, y, false);
        if (y == 0)
            continue;
        int left = cut(below[0], above[0], 0, y - 1, true);
        for (int x = 0; x + 1 < w; ++x) {
            const size_t i     = size_t(x);
            const int    right = cut(below[i + 1], above[i + 1], x + 1, y - 1, true);
            const float  sum   = below[i] + below[i + 1] + above[i] + above[i + 1];
            if (std::array<int, 4> ends{ floor[i], right, roof[i], left }; !std::isnan(sum)) {
                if (*std::min_element(ends.begin(), ends.end()) >= 0) {
                    if ((sum > 0.f) != (below[i] > 0.f))
                        std::swap(ends[1], ends[3]);
                    join(ends[0], ends[1]);
                    join(ends[2], ends[3]);
                } else if (std::sort(ends.begin(), ends.end(), std::greater<int>()); ends[1] >= 0)
                    join(ends[0], ends[1]);
            }
            left = right;
        }
    }
    Polylines out;
    for (bool loops : { false, true })
        for (int start = 0; start < int(cuts.size()); ++start) {
            if (cuts[size_t(start)].next[0] < 0 || (!loops && cuts[size_t(start)].next[1] >= 0))
                continue;
            Polyline line;
            for (int at = start, from = -1; at >= 0;) {
                line.points.emplace_back(cuts[size_t(at)].at);
                const std::array<int, 2> ends = std::exchange(cuts[size_t(at)].next, { -1, -1 });
                from = std::exchange(at, ends[0] == from ? ends[1] : ends[0]);
                if (at == start) {
                    line.points.emplace_back(line.points.front());
                    break;
                }
            }
            out.emplace_back(std::move(line));
        }
    return out;
}

Polygons area_above(const FlexGrid &grid, const Vec3d &corner, const std::vector<float> &level, double z, float above)
{
    const int    nx = grid.size[0], ny = grid.size[1];
    const double at  = std::clamp((z - corner.z()) / grid.cell - 0.5, 0., std::max(0., grid.size[2] - 1.));
    const int    low = std::min(int(at), std::max(0, grid.size[2] - 2)), high = std::min(low + 1, grid.size[2] - 1);
    const float  t   = float(at - low);
    const auto   read = [&](int y, std::vector<float> &out) {
        for (int x = 0; x < nx; ++x)
            out[size_t(x)] = (x == 0 || y == 0 || x == nx - 1 || y == ny - 1 ? 0.f : (1.f - t) * level[grid.index(x, y, low)] + t * level[grid.index(x, y, high)]) - above;
    };
    Polygons out;
    for (const Polyline &line : contours(nx, ny, read, [&](float x, float y) { return Point::new_scale(corner.x() + (x + 0.5) * grid.cell, corner.y() + (y + 0.5) * grid.cell); }))
        if (line.points.size() > 3 && line.points.front() == line.points.back())
            out.emplace_back(Points(line.points.begin(), line.points.end() - 1));
    return union_(out, pftEvenOdd);
}

struct MeshTask
{
    Task                   task;
    std::vector<ExPolygons> cuts;
    double                 cell;
};

void read_part(const ModelObject &object, const PrintObjectConfig &settings, MeshTask &out)
{
    const indexed_triangle_set raw = object.raw_mesh().its;
    BoundingBoxf3              own;
    for (const stl_vertex &v : raw.vertices)
        own.merge(v.cast<double>());
    Task &task  = out.task;
    task.place  = Transform3d::Identity();
    task.turn   = Nonplanar::part_turn(object);
    task.box    = BoundingBoxf3(Vec3d::Zero(), own.size());
    task.source = settings.adaptive_stress_source.value;
    task.loads  = settings.adaptive_stress_loads.value;
    task.file   = settings.nonplanar_stress_file.value;
    task.check  = [] {};
    out.cell    = cell_for(std::abs(its_volume(raw)), own.size());
    const double       step = 0.5 * out.cell;
    std::vector<float> heights;
    for (double z = 0.5 * step; z < own.size().z(); z += step)
        heights.emplace_back(float(own.min.z() + z));
    out.cuts = slice_mesh_ex(raw, heights);
    for (const ModelVolume *volume : object.volumes)
        if (volume->is_negative_volume()) {
            indexed_triangle_set hole = volume->mesh().its;
            its_transform(hole, volume->get_matrix());
            const std::vector<ExPolygons> holes = slice_mesh_ex(hole, heights);
            each(int(out.cuts.size()), [&](int i) { out.cuts[size_t(i)] = diff_ex(out.cuts[size_t(i)], holes[size_t(i)]); });
        }
    for (size_t i = 0; i < out.cuts.size(); ++i) {
        for (ExPolygon &island : out.cuts[i])
            island.translate(-scaled<double>(own.min.x()), -scaled<double>(own.min.y()));
        task.sheets.push_back({ &out.cuts[i], step * double(i), step * double(i + 1) });
    }
}

Transform3d placed(const ModelObject &object)
{
    return object.instances.empty() ? Transform3d::Identity() : object.instances.front()->get_transformation().get_matrix_no_offset();
}

Matrix3d turned(const Transform3d &place)
{
    const Eigen::JacobiSVD<Matrix3d> parts(place.linear(), Eigen::ComputeFullU | Eigen::ComputeFullV);
    return parts.matrixU() * parts.matrixV().transpose();
}

double wall_width(const DynamicPrintConfig &config, const char *key)
{
    const auto  *nozzles = config.option<ConfigOptionFloats>("nozzle_diameter");
    const double nozzle  = nozzles != nullptr && !nozzles->values.empty() ? nozzles->values.front() : 0.4;
    const auto  *width   = config.option<ConfigOptionFloatOrPercent>(key);
    const double set     = width != nullptr ? width->get_abs_value(nozzle) : 0.;
    return set > 0. ? set : ShellWidth * nozzle;
}

std::vector<uint8_t> strip_counts(const Part &part, const MeshTask &mesh, const DynamicPrintConfig &config, const PrintRegionConfig &region, int pairs)
{
    const std::vector<float> field = strip_field(part);
    double                   raise = 0.;
    if (!part.known) {
        const double             height = config.opt_float("layer_height"), line = wall_width(config, "inner_wall_line_width") - height * (1. - 0.25 * PI);
        const double             shell  = wall_width(config, "outer_wall_line_width") - height * (1. - 0.25 * PI) + line * (region.wall_loops.value - 1);
        const double             gap    = 1. - 0.01 * region.sparse_infill_density.value;
        const std::vector<Sheet> &all   = mesh.task.sheets;
        const size_t             stride = std::max<size_t>(1, all.size() / PreviewCuts);
        std::vector<StripRoom>   rooms;
        double                   plastic = 0.;
        for (size_t i = stride / 2; i < all.size(); i += stride) {
            const double     thick  = double(stride) * (all[i].top - all[i].bottom);
            const ExPolygons inside = offset_ex(*all[i].outline, -float(scale_(shell)));
            plastic += thick * sqr(SCALING_FACTOR) * (area(*all[i].outline) - gap * area(inside));
            rooms.push_back({ 0.5 * (all[i].top + all[i].bottom), thick * gap, strip_rings(inside, scale_(line), pairs) });
        }
        raise = raise_for_budget(rooms, [&](double z, float above) { return area_above(part.grid, part.corner, field, z, above); }, pairs, plastic);
    }
    const std::vector<float> levels = strip_levels(pairs, raise);
    std::vector<uint8_t>     out(field.size(), 0);
    for (size_t i = 0; i < out.size(); ++i)
        if (part.grid.plastic[i] >= LeastPlastic)
            out[i] = uint8_t(1 + std::count_if(levels.begin(), levels.end(), [&](float level) { return field[i] >= level; }));
    return out;
}

std::vector<uint8_t> shades(const std::vector<float> &values, const FlexGrid &grid, double low, double high)
{
    std::vector<uint8_t> out(values.size(), 0);
    for (size_t i = 0; i < out.size(); ++i)
        if (grid.plastic[i] >= LeastPlastic)
            out[i] = uint8_t(1 + std::lround(254. * std::clamp((values[i] - low) / (high - low), 0., 1.)));
    return out;
}

}

bool flex_infill(const PrintRegionConfig &config)
{
    return config.adaptive_stress_infill.value && config.sparse_infill_density.value > 0. && config.sparse_infill_density.value < 100.;
}

FlexField::FlexField(const FlexGrid &grid, const Vec3d &corner, std::vector<float> turns, const std::function<void()> &throw_if_canceled)
    : m_size(grid.size), m_cell(grid.cell), m_corner(corner)
{
    FlexGrid                 body = grid;
    const std::vector<float> core = turns;
    for (int z = 0; z < grid.size[2]; ++z)
        for (int y = 0; y < grid.size[1]; ++y)
            for (int x = 0; x < grid.size[0]; ++x) {
                const size_t i = grid.index(x, y, z);
                if (core[i] > 0.f)
                    continue;
                float sum = 0.f, count = 0.f;
                for (int dz = std::max(0, z - 1); dz <= std::min(grid.size[2] - 1, z + 1); ++dz)
                    for (int dy = std::max(0, y - 1); dy <= std::min(grid.size[1] - 1, y + 1); ++dy)
                        for (int dx = std::max(0, x - 1); dx <= std::min(grid.size[0] - 1, x + 1); ++dx)
                            if (const float t = core[grid.index(dx, dy, dz)]; t > 0.f)
                                sum += t, count += 1.f;
                turns[i]        = count > 0.f ? sum / count : 0.f;
                body.plastic[i] = count > 0.f ? RimWeight : 0.f;
            }
    m_phase = flex_warp(body, turns, throw_if_canceled);
}

Polylines FlexField::lines(const BoundingBox &box, double z) const
{
    const int                  nx = m_size[0] + 1, ny = m_size[1] + 1;
    const float                level = float(std::clamp((z - m_corner.z()) / m_cell, 0.5, m_size[2] - 0.5));
    const int                  mid   = int(std::lround(level));
    const std::array<float, 3> wz    = spline(level - float(mid));
    const Vec2d                low   = (unscale(box.min) - m_corner.head<2>()) / m_cell, high = (unscale(box.max) - m_corner.head<2>()) / m_cell;
    const int x0 = std::clamp(int(std::floor(low.x())), 1, m_size[0] - 1), x1 = std::clamp(int(std::ceil(high.x())), x0, m_size[0] - 1);
    const int y0 = std::clamp(int(std::floor(low.y())), 1, m_size[1] - 1), y1 = std::clamp(int(std::ceil(high.y())), y0, m_size[1] - 1);
    const int px = x1 - x0 + 3, py = y1 - y0 + 3;
    std::vector<Vec3f> plane(size_t(px) * size_t(py));
    float              fastest = 0.f;
    for (int y = 0; y < py; ++y)
        for (int x = 0; x < px; ++x) {
            Vec3f sum = Vec3f::Zero();
            for (int k = 0; k < 3; ++k)
                sum += wz[size_t(k)] * m_phase[size_t(x + x0 - 1) + size_t(nx) * (size_t(y + y0 - 1) + size_t(ny) * size_t(std::clamp(mid + k - 1, 0, m_size[2])))];
            const size_t i = size_t(y) * size_t(px) + size_t(x);
            plane[i]       = sum;
            if (x > 0)
                if (const float d = (sum - plane[i - 1]).norm(); d > fastest)
                    fastest = d;
            if (y > 0)
                if (const float d = (sum - plane[i - size_t(px)]).norm(); d > fastest)
                    fastest = d;
        }
    const int fine = std::clamp(int(std::ceil(WaveSteps * fastest)), 1, 32);
    const int w = (x1 - x0) * fine + 1, h = (y1 - y0) * fine + 1;
    if (w < 2 || h < 2)
        return {};
    std::vector<std::array<float, 3>> weights(static_cast<size_t>(fine));
    for (int k = 0; k < fine; ++k)
        weights[size_t(k)] = spline(float(k) / float(fine) - (2 * k >= fine ? 1.f : 0.f));
    const auto node = [fine](int i) { return i / fine + (2 * (i % fine) >= fine ? 1 : 0); };
    std::vector<Vec3f> row(static_cast<size_t>(px));
    std::vector<float> a(static_cast<size_t>(w)), b(a.size()), c(a.size());
    const auto read = [&](int y, std::vector<float> &out) {
        const std::array<float, 3> &wy = weights[size_t(y % fine)];
        const Vec3f                *at = plane.data() + size_t(node(y)) * size_t(px);
        for (int x = 0; x < px; ++x)
            row[size_t(x)] = wy[0] * at[x] + wy[1] * at[x + px] + wy[2] * at[x + 2 * px];
        for (int x = 0; x < w; ++x) {
            const std::array<float, 3> &wx = weights[size_t(x % fine)];
            const Vec3f                *r  = row.data() + node(x);
            const Vec3f                 v  = wx[0] * r[0] + wx[1] * r[1] + wx[2] * r[2];
            a[size_t(x)] = v.x(), b[size_t(x)] = v.y(), c[size_t(x)] = v.z();
        }
        for (int x = 0; x < w; ++x)
            out[size_t(x)] = wave(a[size_t(x)]) * wave(b[size_t(x)] + 0.25f) + wave(b[size_t(x)]) * wave(c[size_t(x)] + 0.25f) + wave(c[size_t(x)]) * wave(a[size_t(x)] + 0.25f);
    };
    const double step   = m_cell / fine;
    const Vec2d  origin = m_corner.head<2>() + m_cell * Vec2d(x0, y0);
    Polylines    out    = contours(w, h, read, [&](float x, float y) { return Point::new_scale(origin.x() + step * x, origin.y() + step * y); });
    for (Polyline &line : out)
        line.simplify(scale_(LineTolerance));
    return out;
}

FlexPlan plan_flex(PrintObject &object, const std::string &blocked)
{
    FlexPlan                 out;
    const PrintObjectConfig &config = object.config();
    std::vector<size_t>      wanted;
    bool                     denser = false;
    for (size_t r = 0; r < object.num_printing_regions(); ++r)
        if (flex_infill(object.printing_region(r).config())) {
            denser = true;
            if (std::any_of(object.layers().begin(), object.layers().end(), [r](const Layer *layer) {
                    return r < layer->regions().size() && !layer->regions()[r]->fill_surfaces.filter_by_type(stInternal).empty();
                }))
                wanted.emplace_back(r);
        }
    bool strips = strip_pairs(config) > 0;
    if (strips)
        out.no_walls = blocked.empty() ? why_no_wall_strips(object) : blocked;
    if (denser)
        out.no_infill = blocked;
    strips = strips && out.no_walls.empty();
    if (!blocked.empty() || (wanted.empty() && !strips))
        return out;
    out.fields.resize(object.num_printing_regions());

    Task   task;
    double volume = 0.;
    for (const Layer *layer : object.layers()) {
        task.sheets.push_back({ &layer->lslices, layer->print_z - layer->height, layer->print_z });
        volume += layer->height * area(layer->lslices) * sqr(SCALING_FACTOR);
    }
    const indexed_triangle_set raw = object.model_object()->raw_mesh().its;
    BoundingBoxf3              own;
    for (const stl_vertex &v : raw.vertices)
        own.merge(v.cast<double>());
    task.place = object.instances().front().model_instance->get_transformation().get_matrix_no_offset();
    for (const stl_vertex &v : raw.vertices)
        task.box.merge(task.place * v.cast<double>());
    const Vec3d shift(-unscale<double>(object.center_offset().x()), -unscale<double>(object.center_offset().y()),
                      object.layers().front()->print_z - object.layers().front()->height - task.box.min.z());
    task.box.translate(shift);
    task.place.pretranslate(shift);
    task.place.translate(own.min);
    task.turn   = task.place.linear() * Nonplanar::part_turn(*object.model_object());
    task.source = config.adaptive_stress_source.value;
    task.loads  = config.adaptive_stress_loads.value;
    task.file   = config.nonplanar_stress_file.value;
    task.check  = [&object] {
        if (object.print()->canceled())
            throw CanceledException();
    };
    const auto start = std::chrono::steady_clock::now();
    const auto spent = [&start] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    const auto tried = [](std::string &why, const auto &step) {
        try {
            step();
        } catch (const CanceledException &) {
            throw;
        } catch (const std::exception &error) {
            why = error.what();
        }
    };
    Part        part;
    std::string failed;
    tried(failed, [&] { part = solve_part(task, cell_for(volume, task.box.size()), false); });
    if (!failed.empty()) {
        if (!wanted.empty())
            out.no_infill = failed;
        if (strips)
            out.no_walls = failed;
        return out;
    }
    if (task.source == AdaptiveStressSource::Loads && !part.known)
        out.guessed = "no load is marked on it";
    const double solved = spent();
    if (!wanted.empty())
        tried(out.no_infill, [&] {
            std::map<std::tuple<double, double, double>, std::shared_ptr<const FlexField>> made;
            for (size_t r : wanted) {
                const double low = 0.01 * object.printing_region(r).config().sparse_infill_density.value, high = 0.01 * config.adaptive_stress_max_density.value;
                if (high <= low)
                    throw RuntimeError("the densest infill is not above the sparse infill density");
                const double turns = FillGyroid::DensityAdjust / (2. * PI * object.printing_region(r).flow(object, frInfill, config.layer_height.value).spacing());
                auto &field = made[{ low, high, turns }];
                if (!field) {
                    std::vector<float> speed = densities(part, low, high);
                    for (float &v : speed)
                        v *= float(turns);
                    field = std::make_shared<const FlexField>(part.grid, part.corner, std::move(speed), task.check);
                }
                out.fields[r] = field;
            }
        });
    const double filled = spent();
    if (strips)
        tried(out.no_walls, [&] {
            const std::vector<float> field = strip_field(part);
            plan_wall_strips(object, [&](double z, float above) { return area_above(part.grid, part.corner, field, z, above); }, !part.known);
        });
    BOOST_LOG_TRIVIAL(info) << "Stress " << object.model_object()->name << ": " << part.grid.size[0] << " x " << part.grid.size[1] << " x " << part.grid.size[2]
                            << " cells of " << part.grid.cell << " mm, solve " << solved << " ms, infill " << filled - solved << " ms, walls " << spent() - filled << " ms";
    return out;
}

FlexPreview preview_flex(const ModelObject &object, const DynamicPrintConfig &config, std::string &why)
{
    PrintObjectConfig settings;
    PrintRegionConfig region;
    settings.apply(config, true);
    region.apply(config, true);
    FlexPreview out;
    try {
        MeshTask mesh;
        read_part(object, settings, mesh);
        const Part part = solve_part(mesh.task, mesh.cell, true);
        out.size        = part.grid.size;
        out.cell        = part.grid.cell;
        out.corner      = part.corner;
        out.stress      = shades(part.stress, part.grid, 0., 1.);
        out.strength    = layer_strength(part.samples, turned(placed(object)).transpose() * Vec3d::UnitZ());
        if (flex_infill(region)) {
            const double low = region.sparse_infill_density.value, high = std::max(low + 1e-3, settings.adaptive_stress_max_density.value);
            out.level = shades(densities(part, low, high), part.grid, low, high);
        }
        if (const int pairs = strip_pairs(settings); pairs > 0) {
            const NonplanarMode mode = settings.nonplanar_mode.value;
            out.no_strips            = mode == NonplanarMode::Off || curved_tops_mode(mode) ? why_no_wall_strips(region) : "it needs flat layers";
            if (out.no_strips.empty())
                out.strips = strip_counts(part, mesh, config, region, pairs);
        }
    } catch (const std::exception &error) {
        why = error.what();
    }
    return out;
}

std::vector<StrengthPose> flex_poses(const ModelObject &object, const DynamicPrintConfig &config, std::string &why)
{
    PrintObjectConfig settings;
    settings.apply(config, true);
    std::vector<StrengthPose> out;
    try {
        MeshTask mesh;
        read_part(object, settings, mesh);
        const Part part = solve_part(mesh.task, mesh.cell, true);
        TriangleMesh solid = object.raw_mesh();
        solid.transform(placed(object), true);
        out = rank_for_strength(solid, turned(placed(object)), part.samples, settings.support_threshold_angle.value);
    } catch (const std::exception &error) {
        why = error.what();
    }
    return out;
}

}
