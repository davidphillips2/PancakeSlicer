#include "StressField.hpp"

#include "HeadEnvelope.hpp"
#include "HeightField.hpp"
#include "LayerSources.hpp"
#include "Multiplanar.hpp"
#include "PatchTools.hpp"
#include "SurfaceClip.hpp"
#include "libslic3r/Exception.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <Eigen/Eigenvalues>
#include <Eigen/IterativeLinearSolvers>
#include <Eigen/SparseCore>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <fast_float/fast_float.h>
#include <nlohmann/json.hpp>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace Slic3r::Nonplanar {

namespace {

constexpr double Beta          = 5.;
constexpr double Overhang      = 45.;
constexpr double LoadedWeight  = 8.;
constexpr double WeightUp      = 0.5;
constexpr double WeightFit     = 4.;
constexpr int    NormalSweeps  = 150;
constexpr double Margin        = 3.;
constexpr double RampHeight    = 2.;
constexpr double SmoothRadius  = 1.;
constexpr double AlignedAngle  = 30.;
constexpr int    MaxVectors    = 2300;
constexpr int    LinearRings   = 3;
constexpr int    Azimuths      = 72;
constexpr int    SpacingRounds = 8;
constexpr double SpacingRelax  = 1.8;

std::string_view trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> tokens(std::string_view s)
{
    std::vector<std::string_view> out;
    for (size_t i = 0; i < s.size();) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r'))
            ++i;
        const size_t begin = i;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != '\r')
            ++i;
        if (i > begin)
            out.push_back(s.substr(begin, i - begin));
    }
    return out;
}

std::optional<int> integer(std::string_view s)
{
    s         = trim(s);
    int value = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc() && end == s.data() + s.size() ? std::optional<int>(value) : std::nullopt;
}

std::optional<double> real(std::string_view s)
{
    s = trim(s);
    if (!s.empty() && s.front() == '+')
        s.remove_prefix(1);
    std::string text(s);
    std::replace_if(text.begin(), text.end(), [](char c) { return c == 'D' || c == 'd'; }, 'E');
    if (const size_t at = text.find_last_of("+-"); at != std::string::npos && at > 0 && (std::isdigit(uint8_t(text[at - 1])) || text[at - 1] == '.'))
        text.insert(at, "E");
    double value = 0.;
    const auto [end, ec] = fast_float::from_chars(text.data(), text.data() + text.size(), value);
    return !text.empty() && ec == std::errc() && end == text.data() + text.size() ? std::optional<double>(value) : std::nullopt;
}

std::string_view next_real(std::string_view &s)
{
    s        = trim(s);
    size_t i = 0;
    const auto digits = [&] {
        while (i < s.size() && (std::isdigit(uint8_t(s[i])) || s[i] == '.'))
            ++i;
    };
    if (i < s.size() && (s[i] == '-' || s[i] == '+'))
        ++i;
    digits();
    if (i < s.size() && (s[i] == 'E' || s[i] == 'e' || s[i] == 'D' || s[i] == 'd')) {
        ++i;
        if (i < s.size() && (s[i] == '-' || s[i] == '+'))
            ++i;
        digits();
    }
    const std::string_view out = s.substr(0, i);
    s.remove_prefix(i);
    return out;
}

template<size_t N> bool read_record(std::string_view line, int &id, std::array<double, N> &values)
{
    if (line.size() > 3) {
        const size_t width = (line.size() - 3) % 12 == 5 ? 5 : 10;
        if (line.size() >= 3 + width + 12 * N)
            if (const std::optional<int> n = integer(line.substr(3, width))) {
                bool ok = true;
                for (size_t k = 0; ok && k < N; ++k)
                    if (const std::optional<double> v = real(line.substr(3 + width + 12 * k, 12)))
                        values[k] = *v;
                    else
                        ok = false;
                if (ok) {
                    id = *n;
                    return true;
                }
            }
    }
    std::string_view rest = trim(line.substr(std::min<size_t>(3, line.size())));
    const size_t     cut  = std::min(rest.find_first_of(" \t"), rest.size());
    const std::optional<int> n = integer(rest.substr(0, cut));
    if (!n)
        return false;
    rest.remove_prefix(cut);
    for (double &value : values)
        if (const std::optional<double> v = real(next_real(rest)))
            value = *v;
        else
            return false;
    id = *n;
    return true;
}

double percentile(std::vector<double> values, double pct)
{
    if (values.empty())
        return 0.;
    std::sort(values.begin(), values.end());
    const double at = 0.01 * pct * double(values.size() - 1);
    const size_t lo = size_t(std::floor(at)), hi = size_t(std::ceil(at));
    return values[lo] + (values[hi] - values[lo]) * (at - double(lo));
}

Vec3d upward(Vec3d d)
{
    for (int axis : { 2, 0, 1 })
        if (std::abs(d[axis]) > 1e-9)
            return d[axis] < 0. ? Vec3d(-d) : d;
    return d;
}

struct AngleHistogram
{
    std::array<double, 901> bins {};
    double total = 0., aligned = 0., score = 0.;

    void add(double cosine, double weight)
    {
        const double c   = std::clamp(std::abs(cosine), 0., 1.);
        const double deg = Geometry::rad2deg(std::acos(c));
        bins[size_t(std::clamp(int(std::lround(10. * deg)), 0, 900))] += weight;
        total += weight;
        aligned += deg <= AlignedAngle ? weight : 0.;
        score += c * c * weight;
    }
    double at(double pct) const
    {
        double sum = 0.;
        for (size_t i = 0; i < bins.size(); ++i)
            if (sum += bins[i]; total > 0. && sum >= 0.01 * pct * total)
                return 0.1 * double(i);
        return 0.;
    }
};

struct Topology
{
    std::vector<std::array<int, 4>> neighbors;
    struct Skin { int tet; Vec3d normal; bool bed; };
    std::vector<Skin> skin;
};

constexpr int Faces[4][3] = { { 1, 2, 3 }, { 0, 2, 3 }, { 0, 1, 3 }, { 0, 1, 2 } };

StressTets make_tets(const FrdResult &frd, const PrincipalStress &stress, const Matrix3d &turn)
{
    StressTets       out;
    std::vector<int> map(frd.nodes.size(), -1);
    out.tets.reserve(frd.tets.size());
    for (const std::array<int, 4> &tet : frd.tets) {
        std::array<int, 4> t;
        for (int k = 0; k < 4; ++k) {
            int &m = map[size_t(tet[k])];
            if (m < 0) {
                m = int(out.nodes.size());
                out.nodes.emplace_back(turn * frd.nodes[size_t(tet[k])]);
            }
            t[k] = m;
        }
        Matrix3d J;
        for (int k = 0; k < 3; ++k)
            J.row(k) = (out.nodes[size_t(t[k + 1])] - out.nodes[size_t(t[0])]).transpose();
        const double det = J.determinant();
        if (!(std::abs(det) > 1e-12))
            continue;
        const Matrix3d       inverse = J.inverse();
        std::array<Vec3d, 4> grad;
        for (int k = 0; k < 3; ++k)
            grad[k + 1] = inverse.col(k);
        grad[0] = -(grad[1] + grad[2] + grad[3]);

        Matrix3d sum = Matrix3d::Zero();
        double   mag = 0.;
        int      n = 0, flagged = 0;
        for (int k : tet)
            if (frd.has_stress[size_t(k)]) {
                const Vec3d d = (turn * stress.dir[size_t(k)]).normalized();
                sum += d * d.transpose();
                mag += stress.mag[size_t(k)];
                flagged += stress.loaded[size_t(k)];
                ++n;
            }
        out.tets.push_back(t);
        out.grad.push_back(grad);
        out.volume.push_back(std::abs(det) / 6.);
        out.dir.push_back(n > 0 ? upward(Eigen::SelfAdjointEigenSolver<Matrix3d>(sum).eigenvectors().col(2)) : Vec3d(Vec3d::UnitZ()));
        out.mag.push_back(n > 0 ? mag / n : 0.);
        out.loaded.push_back(n > 0 && 2 * flagged >= n);
    }
    return out;
}

Topology make_topology(const StressTets &mesh)
{
    struct Face { std::array<int, 3> key; int tet, side; };
    std::vector<Face> faces;
    faces.reserve(4 * mesh.tets.size());
    for (size_t t = 0; t < mesh.tets.size(); ++t)
        for (int s = 0; s < 4; ++s) {
            std::array<int, 3> key { mesh.tets[t][Faces[s][0]], mesh.tets[t][Faces[s][1]], mesh.tets[t][Faces[s][2]] };
            std::sort(key.begin(), key.end());
            faces.push_back({ key, int(t), s });
        }
    std::sort(faces.begin(), faces.end(), [](const Face &a, const Face &b) { return std::tie(a.key, a.tet) < std::tie(b.key, b.tet); });
    BoundingBoxf3 box;
    for (const Vec3d &p : mesh.nodes)
        box.merge(p);
    const double bed = box.min.z() + 1e-3 * box.size().maxCoeff();
    Topology     out;
    out.neighbors.assign(mesh.tets.size(), { -1, -1, -1, -1 });
    for (size_t i = 0; i < faces.size();) {
        if (i + 1 < faces.size() && faces[i].key == faces[i + 1].key) {
            out.neighbors[size_t(faces[i].tet)][size_t(faces[i].side)]         = faces[i + 1].tet;
            out.neighbors[size_t(faces[i + 1].tet)][size_t(faces[i + 1].side)] = faces[i].tet;
            i += 2;
            continue;
        }
        const Vec3d &a = mesh.nodes[size_t(faces[i].key[0])], &b = mesh.nodes[size_t(faces[i].key[1])], &c = mesh.nodes[size_t(faces[i].key[2])];
        const Vec3d  outward = -mesh.grad[size_t(faces[i].tet)][size_t(faces[i].side)];
        out.skin.push_back({ faces[i].tet, outward.normalized(), std::max({ a.z(), b.z(), c.z() }) <= bed });
        ++i;
    }
    return out;
}

void limit_along(Vec3d &n, const Vec3d &d, double limit)
{
    const double s = n.dot(d);
    if (std::abs(s) <= limit)
        return;
    const Vec3d  r = n - s * d;
    const double l = r.norm();
    if (l > 1e-9)
        n = std::sqrt(1. - limit * limit) / l * r + (s > 0. ? limit : -limit) * d;
}

void keep_above(Vec3d &n, const Vec3d &axis, double least)
{
    const double s = n.dot(axis);
    if (s >= least)
        return;
    const Vec3d  r = n - s * axis;
    const double l = r.norm();
    if (l > 1e-9)
        n = least * axis + std::sqrt(1. - least * least) / l * r;
}

std::vector<double> tilt_limits(const HeadEnvelope &body, double max_tilt, double reach)
{
    std::vector<double> out(Azimuths);
    for (int i = 0; i < Azimuths; ++i)
        out[size_t(i)] = std::cos(std::min(max_tilt, body.max_slope(2. * PI * i / Azimuths, body.contact_tolerance, reach)));
    return out;
}

void limit_tilt(Vec3d &n, const std::vector<double> &limits)
{
    const int azimuth = int(std::lround(std::atan2(-n.y(), -n.x()) * Azimuths / (2. * PI)));
    keep_above(n, Vec3d::UnitZ(), limits[size_t((azimuth + Azimuths) % Azimuths)]);
}

std::vector<Vec3d> layer_normals(const StressTets &mesh, const Topology &topology, const std::vector<double> &limits)
{
    const double along = std::sin(Geometry::deg2rad(Beta)), overhang = -std::sin(Geometry::deg2rad(Overhang));
    const size_t count = mesh.tets.size();
    std::vector<std::vector<Vec3d>> skin(count);
    for (const Topology::Skin &face : topology.skin)
        if (!face.bed)
            skin[size_t(face.tet)].push_back(face.normal);
    const auto held = [&](size_t t) { return mesh.loaded[t] || !skin[t].empty(); };
    const auto fit  = [&](size_t t, Vec3d n) {
        for (int round = 0; round < 6; ++round) {
            if (mesh.loaded[t])
                limit_along(n, mesh.dir[t], along);
            for (const Vec3d &face : skin[t])
                keep_above(n, face, overhang);
            limit_tilt(n, limits);
        }
        return n;
    };
    std::vector<Vec3d> normals(count, Vec3d::UnitZ()), next(count);
    for (int sweep = 0; sweep < NormalSweeps; ++sweep) {
        tbb::parallel_for(tbb::blocked_range<size_t>(0, count, 1024), [&](const tbb::blocked_range<size_t> &range) {
            for (size_t t = range.begin(); t < range.end(); ++t) {
                Vec3d sum = held(t) ? Vec3d(WeightFit * fit(t, normals[t])) : Vec3d(0., 0., WeightUp);
                for (int j : topology.neighbors[t])
                    if (j >= 0)
                        sum += normals[size_t(j)];
                next[t] = sum.normalized();
            }
        });
        normals.swap(next);
    }
    for (size_t t = 0; t < count; ++t) {
        if (held(t))
            normals[t] = fit(t, normals[t]);
        limit_tilt(normals[t], limits);
    }
    return normals;
}

std::vector<double> solve_offsets(const StressTets &mesh, const std::vector<Vec3d> &normals, double min_ratio, double max_ratio)
{
    double lowest = std::numeric_limits<double>::max(), highest = std::numeric_limits<double>::lowest();
    for (const Vec3d &p : mesh.nodes)
        lowest = std::min(lowest, p.z()), highest = std::max(highest, p.z());
    std::vector<int> row(mesh.nodes.size(), -1);
    int              rows = 0;
    for (size_t i = 0; i < row.size(); ++i)
        if (mesh.nodes[i].z() > lowest + 1e-3 * (highest - lowest))
            row[i] = rows++;
    std::vector<double> offsets(mesh.nodes.size(), 0.);
    if (rows == 0)
        return offsets;
    using Matrix = Eigen::SparseMatrix<double>;
    std::vector<Eigen::Triplet<double>> entries;
    entries.reserve(16 * mesh.tets.size());
    const double anchor = 1e-6 / std::pow(highest - lowest, 2.);
    const auto   weight = [&mesh](size_t t) { return mesh.volume[t] * (mesh.loaded[t] ? LoadedWeight : 1.); };
    for (size_t t = 0; t < mesh.tets.size(); ++t) {
        const double w = weight(t);
        for (int i = 0; i < 4; ++i) {
            const int r = row[size_t(mesh.tets[t][i])];
            if (r < 0)
                continue;
            entries.emplace_back(r, r, 0.25 * w * anchor);
            for (int j = 0; j < 4; ++j)
                if (const int c = row[size_t(mesh.tets[t][j])]; c >= 0)
                    entries.emplace_back(r, c, w * mesh.grad[t][i].dot(mesh.grad[t][j]));
        }
    }
    Matrix A(rows, rows);
    A.setFromTriplets(entries.begin(), entries.end());
    Eigen::ConjugateGradient<Matrix, Eigen::Lower | Eigen::Upper> solver;
    solver.setTolerance(1e-8);
    solver.setMaxIterations(20000);
    solver.compute(A);
    std::vector<double> spacing(mesh.tets.size(), 1.);
    Eigen::VectorXd     x = Eigen::VectorXd::Zero(rows);
    for (int round = 0; round < SpacingRounds; ++round) {
        Eigen::VectorXd b = Eigen::VectorXd::Zero(rows);
        for (size_t t = 0; t < mesh.tets.size(); ++t) {
            const Vec3d g = weight(t) * (spacing[t] * normals[t] - Vec3d::UnitZ());
            for (int i = 0; i < 4; ++i)
                if (const int r = row[size_t(mesh.tets[t][i])]; r >= 0)
                    b[r] += mesh.grad[t][i].dot(g);
        }
        x = solver.solveWithGuess(b, x);
        BOOST_LOG_TRIVIAL(debug) << "Stress layers: field solve " << rows << " unknowns, " << solver.iterations() << " iterations, residual " << solver.error();
        for (size_t t = 0; t < mesh.tets.size(); ++t) {
            Vec3d g = Vec3d::UnitZ();
            for (int i = 0; i < 4; ++i)
                if (const int r = row[size_t(mesh.tets[t][i])]; r >= 0)
                    g += x[r] * mesh.grad[t][i];
            spacing[t] = std::clamp(spacing[t] + SpacingRelax * (g.dot(normals[t]) - spacing[t]), 1. / max_ratio, 1. / min_ratio);
        }
    }
    for (size_t i = 0; i < row.size(); ++i)
        if (row[i] >= 0)
            offsets[i] = x[row[i]];
    return offsets;
}

struct Voxels
{
    Vec2d              origin;
    double             pitch = 0.5;
    std::array<int, 3> size { 0, 0, 0 };
    std::vector<float> value;

    size_t index(int x, int y, int z) const { return (size_t(z) * size[1] + y) * size[0] + x; }
};

Voxels sample_offsets(const StressTets &mesh, const std::vector<double> &offsets, const HeightField &grid, double height)
{
    Voxels out;
    out.origin = grid.node(0, 0);
    out.pitch  = grid.pitch();
    out.size   = { grid.nx(), grid.ny(), int(std::ceil(height / out.pitch)) + 2 };
    const size_t      count = size_t(out.size[0]) * out.size[1] * out.size[2];
    std::vector<char> known(count, 0);
    out.value.assign(count, 0.f);
    const Vec3d corner(out.origin.x(), out.origin.y(), 0.);
    for (size_t t = 0; t < mesh.tets.size(); ++t) {
        Vec3d lo = mesh.nodes[size_t(mesh.tets[t][0])], hi = lo;
        for (int k : mesh.tets[t])
            lo = lo.cwiseMin(mesh.nodes[size_t(k)]), hi = hi.cwiseMax(mesh.nodes[size_t(k)]);
        int from[3], to[3];
        for (int a = 0; a < 3; ++a) {
            from[a] = std::max(0, int(std::ceil((lo[a] - corner[a]) / out.pitch - 1e-6)));
            to[a]   = std::min(out.size[a] - 1, int(std::floor((hi[a] - corner[a]) / out.pitch + 1e-6)));
        }
        for (int z = from[2]; z <= to[2]; ++z)
            for (int y = from[1]; y <= to[1]; ++y)
                for (int x = from[0]; x <= to[0]; ++x) {
                    const Vec3d d      = corner + out.pitch * Vec3d(x, y, z) - mesh.nodes[size_t(mesh.tets[t][0])];
                    double      value  = 0.;
                    bool        inside = true;
                    for (int k = 0; inside && k < 4; ++k) {
                        const double share = (k == 0 ? 1. : 0.) + mesh.grad[t][k].dot(d);
                        inside             = share >= -1e-6;
                        value += share * offsets[size_t(mesh.tets[t][k])];
                    }
                    if (inside)
                        out.value[out.index(x, y, z)] = float(value), known[out.index(x, y, z)] = 1;
                }
    }

    const std::ptrdiff_t stride[3] = { 1, out.size[0], std::ptrdiff_t(out.size[0]) * out.size[1] };
    const auto           near      = [&](size_t v, const auto &use) {
        const int at[3] = { int(v % size_t(stride[1])), int(v / size_t(stride[1]) % size_t(out.size[1])), int(v / size_t(stride[2])) };
        for (int a = 0; a < 3; ++a)
            for (int s : { -1, 1 })
                if (at[a] + s >= 0 && at[a] + s < out.size[a])
                    use(size_t(std::ptrdiff_t(v) + s * stride[a]), at[a] + 2 * s >= 0 && at[a] + 2 * s < out.size[a] ? s * stride[a] : 0);
    };
    std::vector<size_t> ring;
    const auto          queue = [&](size_t v, std::vector<size_t> &next) {
        near(v, [&](size_t n, std::ptrdiff_t) {
            if (known[n] == 0)
                known[n] = 2, next.push_back(n);
        });
    };
    for (size_t v = 0; v < count; ++v)
        if (known[v] == 1)
            queue(v, ring);
    for (int reach = 1; !ring.empty(); ++reach) {
        std::vector<float> filled(ring.size());
        for (size_t i = 0; i < ring.size(); ++i) {
            double sum = 0.;
            int    n   = 0;
            near(ring[i], [&](size_t v, std::ptrdiff_t beyond) {
                if (known[v] != 1)
                    return;
                double value = out.value[v];
                if (const size_t far = size_t(std::ptrdiff_t(v) + beyond); reach <= LinearRings && beyond != 0 && known[far] == 1)
                    value += value - out.value[far];
                sum += value, ++n;
            });
            filled[i] = float(sum / std::max(1, n));
        }
        std::vector<size_t> next;
        for (size_t i = 0; i < ring.size(); ++i)
            out.value[ring[i]] = filled[i], known[ring[i]] = 1;
        for (size_t v : ring)
            queue(v, next);
        ring.swap(next);
    }
    return out;
}

void smooth(Voxels &field, int radius)
{
    const std::ptrdiff_t stride[3] = { 1, field.size[0], std::ptrdiff_t(field.size[0]) * field.size[1] };
    for (int pass = 0; pass < 2; ++pass)
        for (int axis = 0; axis < 3; ++axis) {
            const int u = axis == 0 ? 1 : 0, v = axis == 2 ? 1 : 2, n = field.size[axis];
            tbb::parallel_for(tbb::blocked_range<int>(0, field.size[v]), [&](const tbb::blocked_range<int> &range) {
                std::vector<float> line(static_cast<size_t>(n));
                for (int j = range.begin(); j < range.end(); ++j)
                    for (int i = 0; i < field.size[u]; ++i) {
                        float *at = field.value.data() + i * stride[u] + j * stride[v];
                        for (int k = 0; k < n; ++k)
                            line[size_t(k)] = at[k * stride[axis]];
                        const auto pick = [&](int k) { return double(line[size_t(std::clamp(k, 0, n - 1))]); };
                        double     sum  = 0.;
                        for (int k = -radius; k <= radius; ++k)
                            sum += pick(k);
                        for (int k = 0; k < n; ++k) {
                            at[k * stride[axis]] = float(sum / (2 * radius + 1));
                            sum += pick(k + radius + 1) - pick(k - radius);
                        }
                    }
            });
        }
}

StackLayerField stack_levels(const PrintObject &object, const Voxels &offsets, const HeightField &grid, const SourceParams &P, const HeadEnvelope &body, double cap,
                             double height, double &lowered)
{
    const double base = P.first - P.h;
    const size_t N    = grid.data().size();
    const int    nz   = offsets.size[2];
    std::vector<float> level_at(offsets.value.size());
    for (size_t n = 0; n < N; ++n)
        for (int j = 0; j < nz; ++j) {
            const double z = j * offsets.pitch, t = std::clamp((z - P.z0) / RampHeight, 0., 1.);
            const double g = z + t * t * (3. - 2. * t) * offsets.value[size_t(j) * N + n];
            level_at[size_t(j) * N + n] = float(j > 0 ? std::max(g, level_at[size_t(j - 1) * N + n] + 1e-4) : g);
        }
    double top = height;
    for (size_t n = 0; n < N; ++n)
        top = std::max(top, double(level_at[size_t(nz - 1) * N + n]));
    const int nk = int(std::ceil((top - base) / P.h)) + 2;
    std::vector<std::vector<float>> levels(static_cast<size_t>(nk));
    std::vector<double>             lower(static_cast<size_t>(nk), 0.);
    tbb::parallel_for(tbb::blocked_range<int>(0, nk), [&](const tbb::blocked_range<int> &range) {
        for (int k = range.begin(); k < range.end(); ++k) {
            const double level = base + k * P.h;
            if (level <= P.z0 + EPSILON)
                continue;
            throw_if_canceled(object);
            HeightField slice = grid;
            for (size_t n = 0; n < N; ++n) {
                int lo = 0, hi = nz - 1;
                if (level >= level_at[size_t(hi) * N + n]) {
                    slice.data()[n] = float(hi * offsets.pitch + level - level_at[size_t(hi) * N + n]);
                    continue;
                }
                while (hi - lo > 1) {
                    const int mid = (lo + hi) / 2;
                    (level_at[size_t(mid) * N + n] <= level ? lo : hi) = mid;
                }
                const double a = level_at[size_t(lo) * N + n], b = level_at[size_t(hi) * N + n];
                slice.data()[n] = float((lo + std::clamp((level - a) / (b - a), 0., 1.)) * offsets.pitch);
            }
            const HeightField clear = slope_cap_minorant(head_lipschitz_minorant(slice, body, 8), std::atan(cap));
            for (size_t n = 0; n < N; ++n)
                lower[size_t(k)] = std::max(lower[size_t(k)], double(slice.data()[n] - clear.data()[n]));
            levels[size_t(k)] = clear.data();
        }
    });
    lowered = *std::max_element(lower.begin(), lower.end());
    StackLayerField field;
    field.reset(grid.origin(), grid.pitch(), grid.nx(), grid.ny(), P.h, nk, P.z0 - base);
    for (int k = 1; k < nk; ++k)
        if (!levels[size_t(k)].empty())
            for (size_t n = 0; n < N; ++n) {
                const double below = field.data()[size_t(k - 1) * N + n];
                field.data()[size_t(k) * N + n] = float(std::clamp(levels[size_t(k)][n] - base, below + P.min_ratio * P.h, below + P.max_ratio * P.h));
            }
    return field;
}

std::string size_text(const Vec3d &size)
{
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << size.x() << " × " << size.y() << " × " << size.z() << " mm";
    return out.str();
}

double rounded(double value, double scale) { return std::round(value * scale) / scale; }

void fit_to_part(StressTets &tets, const BoundingBoxf3 &part)
{
    BoundingBoxf3 result;
    for (const std::array<int, 4> &tet : tets.tets)
        for (int k : tet)
            result.merge(tets.nodes[size_t(k)]);
    if (tets.tets.empty())
        throw RuntimeError("the stress result has no solid elements");
    if (const Vec3d gap = (part.size() - result.size()).cwiseAbs(); (gap.array() > (0.02 * part.size()).array().max(0.5)).any())
        throw RuntimeError("the stress result measures " + size_text(result.size()) + " but the part " + size_text(part.size()) +
                           ": the result must come from this same part, in millimetres");
    const Vec3d shift = part.min - result.min;
    for (Vec3d &p : tets.nodes)
        p += shift;
}

}

BoundingBoxf3 FrdResult::bbox() const
{
    BoundingBoxf3 out;
    for (const std::array<int, 4> &tet : tets)
        for (int k : tet)
            out.merge(nodes[size_t(k)]);
    return out;
}

Vec3d StressTets::centroid(size_t tet) const
{
    Vec3d sum = Vec3d::Zero();
    for (int k : tets[tet])
        sum += nodes[size_t(k)];
    return 0.25 * sum;
}

FrdResult parse_frd(const std::string &path)
{
    boost::nowide::ifstream in(path, std::ios::binary);
    if (!in)
        throw RuntimeError("cannot open the stress result " + path);
    enum class Block { None, Nodes, Elements, Header, Stress, Skip } block = Block::None;
    struct Element { int type = 0; std::vector<int> nodes; };
    struct Stress { std::vector<std::string> components; std::vector<int> ids; std::vector<std::array<double, 6>> values; };
    FrdResult            out;
    std::vector<Element> elements;
    Stress               current, last;
    bool                 wide = true;
    size_t               row  = 0;
    const auto broken = [&](const char *what) {
        throw RuntimeError(std::string("unreadable ") + what + " on line " + std::to_string(row) + " of the .frd file");
    };
    for (std::string line; std::getline(in, line);) {
        ++row;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const std::string_view text(line), key = text.substr(0, 3);
        if (key == " -1") {
            int id = 0;
            if (block == Block::Nodes) {
                std::array<double, 3> p;
                if (!read_record(text, id, p))
                    broken("node");
                out.ids.push_back(id);
                out.nodes.emplace_back(p[0], p[1], p[2]);
            } else if (block == Block::Stress) {
                std::array<double, 6> s;
                if (!read_record(text, id, s))
                    broken("stress");
                current.ids.push_back(id);
                current.values.push_back(s);
            } else if (block == Block::Elements) {
                const std::vector<std::string_view> fields = tokens(text);
                const std::optional<int>            type   = wide ? (fields.size() > 2 ? integer(fields[2]) : std::nullopt) :
                                                                    (text.size() >= 13 ? integer(text.substr(8, 5)) : std::nullopt);
                if (!type)
                    broken("element");
                elements.push_back({ *type, {} });
            }
            continue;
        }
        if (key == " -2") {
            if (block == Block::Elements && !elements.empty()) {
                Element &element = elements.back();
                if (wide) {
                    const std::vector<std::string_view> fields = tokens(text);
                    for (size_t i = 1; i < fields.size(); ++i)
                        if (const std::optional<int> n = integer(fields[i]))
                            element.nodes.push_back(*n);
                        else
                            broken("element");
                } else
                    for (size_t at = 3; at + 5 <= text.size(); at += 5)
                        if (const std::optional<int> n = integer(text.substr(at, 5)))
                            element.nodes.push_back(*n);
            }
            continue;
        }
        if (key == " -3") {
            if (block == Block::Stress) {
                last = std::move(current);
                ++out.stress_blocks;
            }
            block = Block::None;
            continue;
        }
        const std::string_view head = trim(text);
        const auto starts = [&head](std::string_view prefix) { return head.substr(0, prefix.size()) == prefix; };
        if (starts("2C") || starts("3C")) {
            const std::vector<std::string_view> fields = tokens(head);
            if (fields.size() > 2 && (fields.back() == "2" || fields.back() == "3"))
                throw RuntimeError("binary .frd files are not supported: write the result as ASCII (*NODE FILE / *EL FILE without BINARY)");
            block = starts("2C") ? Block::Nodes : Block::Elements;
            wide  = fields.size() < 3 || fields.back() != "0";
        } else if (starts("100C")) {
            block   = Block::Header;
            current = Stress();
        } else if (key == " -4" && block == Block::Header) {
            const std::vector<std::string_view> fields = tokens(text);
            block = fields.size() > 1 && fields[1] == "STRESS" ? Block::Stress : Block::Skip;
        } else if (key == " -5" && block == Block::Stress) {
            const std::vector<std::string_view> fields = tokens(text);
            current.components.emplace_back(fields.size() > 1 ? fields[1] : std::string_view());
        }
    }
    if (out.nodes.empty())
        throw RuntimeError("no node block: this is not a CalculiX .frd result");
    if (out.stress_blocks == 0)
        throw RuntimeError("no STRESS block: request stress (S) output in the FEA step");
    std::unordered_map<int, int> index;
    index.reserve(out.ids.size());
    for (size_t i = 0; i < out.ids.size(); ++i)
        index[out.ids[i]] = int(i);
    for (const Element &element : elements) {
        const size_t corners = element.type == 3 ? 4 : element.type == 6 ? 10 : 0;
        if (corners == 0) {
            ++out.skipped_elements;
            continue;
        }
        if (element.nodes.size() < corners)
            throw RuntimeError("a tetrahedron in the .frd file lists too few nodes");
        std::array<int, 4> tet;
        for (size_t k = 0; k < 4; ++k) {
            const auto it = index.find(element.nodes[k]);
            if (it == index.end())
                throw RuntimeError("element node " + std::to_string(element.nodes[k]) + " is missing from the node block");
            tet[k] = it->second;
        }
        out.tets.push_back(tet);
    }
    if (out.tets.empty())
        throw RuntimeError("no tetrahedra (C3D4 or C3D10): mesh the part with tetrahedra");
    static const std::array<const char *, 6> names { "SXX", "SYY", "SZZ", "SXY", "SYZ", "SZX" };
    std::array<size_t, 6>                    column;
    for (size_t c = 0; c < names.size(); ++c) {
        const auto it = std::find(last.components.begin(), last.components.end(), names[c]);
        column[c]     = size_t(it - last.components.begin());
        if (column[c] >= 6)
            throw RuntimeError("the STRESS block has no " + std::string(names[c]) + " component");
    }
    out.stress.assign(out.nodes.size(), {});
    out.has_stress.assign(out.nodes.size(), 0);
    for (size_t i = 0; i < last.ids.size(); ++i)
        if (const auto it = index.find(last.ids[i]); it != index.end()) {
            std::array<double, 6> s;
            for (size_t c = 0; c < 6; ++c)
                s[c] = last.values[i][column[c]];
            if (std::all_of(s.begin(), s.end(), [](double v) { return std::isfinite(v); }))
                out.stress[size_t(it->second)] = s, out.has_stress[size_t(it->second)] = 1;
        }
    return out;
}

PrincipalStress compute_principal_stress(const FrdResult &frd, double threshold, double tension_ratio)
{
    const size_t    count = frd.nodes.size();
    PrincipalStress out;
    out.dir.assign(count, Vec3d::Zero());
    out.mag.assign(count, 0.);
    out.confidence.assign(count, 0.);
    out.sign.assign(count, 0);
    out.loaded.assign(count, 0);
    tbb::parallel_for(tbb::blocked_range<size_t>(0, count, 1024), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t i = range.begin(); i < range.end(); ++i) {
            if (!frd.has_stress[i])
                continue;
            const std::array<double, 6> &s = frd.stress[i];
            Eigen::Matrix3d              tensor;
            tensor << s[0], s[3], s[5], s[3], s[1], s[4], s[5], s[4], s[2];
            const Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> solver(tensor);
            const Vec3d  sigma   = solver.eigenvalues();
            const bool   tension = sigma[2] > 0. && sigma[2] >= tension_ratio * std::abs(sigma[0]);
            const int    pick    = tension ? 2 : 0;
            out.dir[i]           = upward(solver.eigenvectors().col(pick));
            out.mag[i]           = std::abs(sigma[pick]);
            out.sign[i]          = sigma[pick] > 0. ? 1 : sigma[pick] < 0. ? -1 : 0;
            const double gap     = std::abs(sigma[1] - sigma[pick]);
            out.confidence[i]    = std::clamp(gap / std::max(out.mag[i], 1e-12), 0., 1.);
        }
    });
    std::vector<double> mags;
    for (size_t i = 0; i < count; ++i)
        if (frd.has_stress[i])
            mags.push_back(out.mag[i]);
    StressSummary &sum   = out.summary;
    sum.nodes            = mags.size();
    sum.elements         = frd.tets.size();
    sum.skipped_elements = frd.skipped_elements;
    sum.stress_blocks    = frd.stress_blocks;
    sum.peak_mpa         = mags.empty() ? 0. : *std::max_element(mags.begin(), mags.end());
    sum.ref_p95_mpa      = percentile(std::move(mags), 95.);
    sum.threshold_mpa    = threshold * sum.ref_p95_mpa;
    size_t tension = 0, unsure = 0;
    for (size_t i = 0; i < count; ++i)
        if (frd.has_stress[i] && out.mag[i] > 0. && out.mag[i] >= sum.threshold_mpa) {
            out.loaded[i] = 1;
            ++sum.loaded_nodes;
            tension += out.sign[i] > 0;
            unsure += out.confidence[i] < 0.1;
        }
    const double loaded    = double(std::max<size_t>(sum.loaded_nodes, 1));
    sum.loaded_pct         = 100. * double(sum.loaded_nodes) / double(std::max<size_t>(sum.nodes, 1));
    sum.tension_pct        = 100. * double(tension) / loaded;
    sum.low_confidence_pct = 100. * double(unsure) / loaded;
    return out;
}

std::string inspect_frd_json(const std::string &path, double threshold, double tension_ratio)
{
    using nlohmann::json;
    const FrdResult       frd    = parse_frd(path);
    const PrincipalStress stress = compute_principal_stress(frd, threshold, tension_ratio);
    const StressSummary  &sum    = stress.summary;
    const BoundingBoxf3   box    = frd.bbox();
    const Vec3d           size   = box.size();
    std::vector<char>     used(frd.nodes.size(), 0);
    for (const std::array<int, 4> &tet : frd.tets)
        for (int k : tet)
            used[size_t(k)] = frd.has_stress[size_t(k)];
    std::vector<size_t> picked;
    double              voxel = size.maxCoeff() / 96.;
    for (;; voxel *= 1.05) {
        std::unordered_map<uint64_t, std::pair<double, size_t>> cells;
        for (size_t i = 0; i < used.size() && cells.size() <= size_t(MaxVectors); ++i)
            if (used[i]) {
                const Vec3d    at   = (frd.nodes[i] - box.min) / voxel;
                const Vec3d    cell = at.array().floor();
                const double   d    = (at - cell - Vec3d(0.5, 0.5, 0.5)).squaredNorm();
                const uint64_t key  = (uint64_t(cell.x()) << 42) | (uint64_t(cell.y()) << 21) | uint64_t(cell.z());
                const auto [it, added] = cells.try_emplace(key, d, i);
                if (!added && d < it->second.first)
                    it->second = { d, i };
            }
        if (cells.size() > size_t(MaxVectors))
            continue;
        for (const auto &[key, best] : cells)
            picked.push_back(best.second);
        break;
    }
    std::sort(picked.begin(), picked.end());
    json pos = json::array(), dir = json::array(), cls = json::array(), mag = json::array();
    for (size_t i : picked) {
        for (int a = 0; a < 3; ++a)
            pos.push_back(rounded(frd.nodes[i][a], 1e3)), dir.push_back(rounded(stress.dir[i][a], 1e4));
        cls.push_back(!stress.loaded[i] ? 0 : stress.sign[i] > 0 ? 1 : 2);
        mag.push_back(rounded(stress.mag[i], 1e4));
    }
    const auto vec = [](const Vec3d &v) { return json::array({ rounded(v.x(), 1e4), rounded(v.y(), 1e4), rounded(v.z(), 1e4) }); };
    json out;
    out["summary"] = { { "nodes", sum.nodes }, { "elements", sum.elements }, { "skipped_elements", sum.skipped_elements }, { "stress_blocks", sum.stress_blocks },
                       { "loaded_nodes", sum.loaded_nodes }, { "loaded_pct", rounded(sum.loaded_pct, 10.) }, { "tension_pct", rounded(sum.tension_pct, 10.) },
                       { "low_confidence_pct", rounded(sum.low_confidence_pct, 10.) }, { "ref_p95_mpa", rounded(sum.ref_p95_mpa, 1e4) },
                       { "threshold_mpa", rounded(sum.threshold_mpa, 1e4) }, { "peak_mpa", rounded(sum.peak_mpa, 1e4) } };
    out["bbox"]    = { { "min", vec(box.min) }, { "max", vec(box.max) }, { "size", vec(size) } };
    out["vectors"] = { { "pos", std::move(pos) }, { "dir", std::move(dir) }, { "cls", std::move(cls) }, { "mag", std::move(mag) }, { "voxel", rounded(voxel, 1e4) } };
    return out.dump();
}

StressLayerField::StressLayerField(StackLayerField levels, double base, double offset, double slope, bool whole_levels, StressTets tets, const StressSummary &summary)
    : m_levels(std::move(levels)), m_base(base), m_offset(offset), m_slope(slope), m_whole_levels(whole_levels), m_tets(std::move(tets)), m_summary(summary)
{
    Vec2d sum = Vec2d::Zero();
    for (size_t t = 0; t < m_tets.tets.size(); ++t)
        if (m_tets.loaded[t]) {
            const Vec3d  n = this->gradient(m_tets.centroid(t)).normalized();
            const Vec3d &d = m_tets.dir[t];
            const Vec3d  p = d - d.dot(n) * n;
            sum += m_tets.mag[t] * m_tets.volume[t] * Vec2d(p.x() * p.x() - p.y() * p.y(), 2. * p.x() * p.y());
        }
    const double degrees = rounded(Geometry::rad2deg(0.5 * std::atan2(sum.y(), sum.x())), 100.);
    m_fill_angle         = Geometry::deg2rad(degrees < 0. ? degrees + 180. : std::abs(degrees));
}

double StressLayerField::phi(const Vec3d &p) const
{
    return p.z() <= m_base ? p.z() : m_levels.phi(p - Vec3d(0., 0., m_offset)) + m_offset;
}

double StressLayerField::z_at(const Vec2d &xy, double level) const
{
    return level <= m_base ? level : m_levels.z_at(xy, level - m_offset) + m_offset;
}

Vec3d StressLayerField::gradient(const Vec3d &p) const
{
    return p.z() <= m_base ? Vec3d(Vec3d::UnitZ()) : m_levels.gradient(p - Vec3d(0., 0., m_offset));
}

StressAlignmentStats StressLayerField::evaluate_alignment(const GCodeProcessorResult &result, const Vec3d &plate_offset) const
{
    StressAlignmentStats out;
    out.summary = m_summary;
    AngleHistogram layers, flat_layers, beads, flat_beads;
    BoundingBoxf3  box;
    size_t         loaded = 0;
    for (size_t t = 0; t < m_tets.tets.size(); ++t) {
        if (!m_tets.loaded[t])
            continue;
        ++loaded;
        const Vec3d &d      = m_tets.dir[t];
        const double w      = m_tets.volume[t];
        const Vec3d  normal = this->gradient(m_tets.centroid(t)).normalized();
        const auto   in_plane = [&d](const Vec3d &n) { return std::sqrt(std::max(0., 1. - std::pow(n.dot(d), 2.))); };
        layers.add(in_plane(normal), w);
        flat_layers.add(in_plane(Vec3d::UnitZ()), w);
        for (double s : { -1., 1. })
            flat_beads.add(std::sqrt(0.5) * (d.x() + s * d.y()), 0.5 * w);
        for (int k : m_tets.tets[t])
            box.merge(m_tets.nodes[size_t(k)]);
    }
    if (loaded > 0) {
        const Vec3d      size = box.size();
        const double     cell = std::max(0.5, std::cbrt(std::max(1e-9, size.x() * size.y() * size.z()) / double(loaded)));
        const std::array<int, 3> cells { int(size.x() / cell) + 1, int(size.y() / cell) + 1, int(size.z() / cell) + 1 };
        std::vector<std::vector<int>> bins(size_t(cells[0]) * cells[1] * cells[2]);
        const auto at = [&](const Vec3d &p, int a) { return std::clamp(int(std::floor((p[a] - box.min[a]) / cell)), 0, cells[a] - 1); };
        for (size_t t = 0; t < m_tets.tets.size(); ++t) {
            if (!m_tets.loaded[t])
                continue;
            Vec3d lo = m_tets.nodes[size_t(m_tets.tets[t][0])], hi = lo;
            for (int k : m_tets.tets[t])
                lo = lo.cwiseMin(m_tets.nodes[size_t(k)]), hi = hi.cwiseMax(m_tets.nodes[size_t(k)]);
            for (int z = at(lo, 2); z <= at(hi, 2); ++z)
                for (int y = at(lo, 1); y <= at(hi, 1); ++y)
                    for (int x = at(lo, 0); x <= at(hi, 0); ++x)
                        bins[(size_t(z) * cells[1] + y) * cells[0] + x].push_back(int(t));
        }
        const auto find = [&](const Vec3d &p) {
            if ((p.array() < box.min.array()).any() || (p.array() > box.max.array()).any())
                return -1;
            for (int t : bins[(size_t(at(p, 2)) * cells[1] + at(p, 1)) * cells[0] + at(p, 0)]) {
                const Vec3d d      = p - m_tets.nodes[size_t(m_tets.tets[size_t(t)][0])];
                bool        inside = true;
                for (int k = 0; inside && k < 4; ++k)
                    inside = (k == 0 ? 1. : 0.) + m_tets.grad[size_t(t)][k].dot(d) >= -1e-6;
                if (inside)
                    return t;
            }
            return -1;
        };
        Vec3d last = Vec3d::Zero();
        for (const GCodeProcessorResult::MoveVertex &move : result.moves) {
            const Vec3d         tip  = move.position.cast<double>() - plate_offset;
            const Vec3d         from = std::exchange(last, tip);
            const ExtrusionRole role = move.extrusion_role;
            if (move.type != EMoveType::Extrude || move.internal_only || (!is_perimeter(role) && !is_infill(role) && role != erGapFill))
                continue;
            const Vec3d  step   = tip - from;
            const double length = step.norm();
            if (length < 1e-6)
                continue;
            const int n = std::max(1, int(std::ceil(length)));
            for (int k = 0; k < n; ++k)
                if (const int t = find(from + (k + 0.5) / n * step - Vec3d(0., 0., 0.5 * move.height)); t >= 0)
                    beads.add(step.dot(m_tets.dir[size_t(t)]) / length, length / n);
        }
    }
    out.layer_angle_median_deg      = layers.at(50.);
    out.layer_angle_p90_deg         = layers.at(90.);
    out.flat_layer_angle_median_deg = flat_layers.at(50.);
    out.flat_layer_angle_p90_deg    = flat_layers.at(90.);
    out.bead_angle_median_deg       = beads.at(50.);
    out.bead_angle_p90_deg          = beads.at(90.);
    out.flat_bead_angle_median_deg  = flat_beads.at(50.);
    out.flat_bead_angle_p90_deg     = flat_beads.at(90.);
    if (beads.total > 0.) {
        out.bead_aligned_pct     = 100. * beads.aligned / beads.total;
        out.bead_alignment_score = beads.score / beads.total;
    }
    if (flat_beads.total > 0.) {
        out.flat_bead_aligned_pct     = 100. * flat_beads.aligned / flat_beads.total;
        out.flat_bead_alignment_score = flat_beads.score / flat_beads.total;
    }
    return out;
}

Matrix3d part_turn(const ModelObject &object)
{
    size_t             parts = 0;
    const ModelVolume *part  = nullptr;
    for (const ModelVolume *volume : object.volumes)
        if (volume->is_model_part())
            ++parts, part = volume;
    return parts == 1 ? Matrix3d(part->get_matrix().linear()) : Matrix3d(Matrix3d::Identity());
}

FlexSamples stress_tensors(const std::string &path, const Matrix3d &turn, const BoundingBoxf3 &part)
{
    const FrdResult frd  = parse_frd(path);
    StressTets      tets = make_tets(frd, compute_principal_stress(frd, 0., 1.), turn);
    fit_to_part(tets, part);
    const Eigen::JacobiSVD<Matrix3d> svd(turn, Eigen::ComputeFullU | Eigen::ComputeFullV);
    const Matrix3d                   R = svd.matrixU() * svd.matrixV().transpose();
    FlexSamples                      out;
    out.cases = 1;
    for (const std::array<int, 4> &tet : frd.tets) {
        Matrix3d sum = Matrix3d::Zero(), side;
        int      n   = 0;
        for (int k : tet)
            if (frd.has_stress[size_t(k)]) {
                const std::array<double, 6> &s = frd.stress[size_t(k)];
                Matrix3d                     tensor;
                tensor << s[0], s[3], s[5], s[3], s[1], s[4], s[5], s[4], s[2];
                sum += tensor;
                ++n;
            }
        if (n == 0)
            continue;
        for (int k = 0; k < 3; ++k)
            side.row(k) = (frd.nodes[size_t(tet[k + 1])] - frd.nodes[size_t(tet[0])]).transpose();
        const Matrix3d t = R * (sum / n) * R.transpose();
        out.weight.emplace_back(float(std::abs(side.determinant()) / 6.));
        out.stress.push_back({ float(t(0, 0)), float(t(1, 1)), float(t(2, 2)), float(t(1, 2)), float(t(0, 2)), float(t(0, 1)) });
    }
    return out;
}

std::vector<float> sample_stress(const std::string &path, const Matrix3d &turn, const BoundingBoxf3 &part, const Vec3d &corner, double cell, const std::array<int, 3> &size)
{
    const FrdResult frd  = parse_frd(path);
    StressTets      tets = make_tets(frd, compute_principal_stress(frd, 0., 1.), turn);
    fit_to_part(tets, part);
    const Vec3d middle = corner + 0.5 * cell * Vec3d::Ones();
    for (Vec3d &p : tets.nodes)
        p.z() -= middle.z();
    std::vector<double> stress(tets.nodes.size(), 0.), share(tets.nodes.size(), 0.);
    for (size_t t = 0; t < tets.tets.size(); ++t)
        for (int k : tets.tets[t]) {
            stress[size_t(k)] += tets.volume[t] * tets.mag[t];
            share[size_t(k)] += tets.volume[t];
        }
    for (size_t i = 0; i < stress.size(); ++i)
        stress[i] /= std::max(share[i], 1e-12);
    const HeightField  grid(BoundingBoxf(middle.head<2>(), middle.head<2>() + cell * Vec2d(size[0] - 1, size[1] - 1)), cell, 0.f);
    const Voxels       voxels = sample_offsets(tets, stress, grid, cell * size[2]);
    std::vector<float> out(size_t(size[0]) * size_t(size[1]) * size_t(size[2]), 0.f);
    for (int z = 0; z < size[2]; ++z)
        for (int y = 0; y < size[1]; ++y)
            for (int x = 0; x < size[0]; ++x)
                out[(size_t(z) * size_t(size[1]) + size_t(y)) * size_t(size[0]) + size_t(x)] =
                    voxels.value[voxels.index(std::min(x, voxels.size[0] - 1), std::min(y, voxels.size[1] - 1), z)];
    return out;
}

std::shared_ptr<const StressLayerField> build_stress_field(const PrintObject &object, std::string *why)
{
    const auto fail = [why](const std::string &reason) {
        if (why != nullptr)
            *why = reason;
        return nullptr;
    };
    const PrintObjectConfig &cfg = object.config();
    FrdResult                frd;
    try {
        frd = parse_frd(cfg.nonplanar_stress_file.value);
    } catch (const RuntimeError &ex) {
        return fail(ex.what());
    }
    const PrincipalStress stress = compute_principal_stress(frd, cfg.nonplanar_stress_threshold.value, cfg.nonplanar_stress_tension_ratio.value);
    if (stress.summary.loaded_nodes == 0)
        return fail("the stress result carries no load");
    throw_if_canceled(object);

    const indexed_triangle_set mesh = slicing_frame_mesh(object);
    BoundingBoxf3              part;
    for (const stl_vertex &v : mesh.vertices)
        part.merge(v.cast<double>());
    StressTets tets = make_tets(frd, stress, object.instances().front().model_instance->get_transformation().get_matrix_no_offset().linear() * part_turn(*object.model_object()));
    try {
        fit_to_part(tets, part);
    } catch (const RuntimeError &ex) {
        return fail(ex.what());
    }

    const SourceParams P     = source_params(object);
    const double       pitch = std::clamp(std::max(part.size().x(), part.size().y()) / 250., 0.5, 1.);
    const HeightField  grid(BoundingBoxf(part.min.head<2>() - Vec2d(Margin, Margin), part.max.head<2>() + Vec2d(Margin, Margin)), pitch, 0.f);
    const HeadEnvelope head      = resolve_head_envelope(object.print()->config());
    const double       inflation = 0.6 * P.nozzle + 0.25 + 0.3 + 0.5 * pitch;
    const bool         whole     = object.print()->objects().size() == 1 && object.instances().size() == 1 && !object.has_support();
    const double       cap       = whole ? P.cap : banded_slope_cap(head, inflation, P.cap);
    const double       height    = part.max.z();

    const Topology            topology = make_topology(tets);
    const HeadEnvelope        body     = morph_body(head, inflation, false);
    const std::vector<Vec3d>  normals  = layer_normals(tets, topology, tilt_limits(body, std::atan(cap), part.size().head<2>().norm()));
    throw_if_canceled(object);
    const std::vector<double> offsets = solve_offsets(tets, normals, P.min_ratio, P.max_ratio);
    throw_if_canceled(object);
    Voxels voxels = sample_offsets(tets, offsets, grid, height);
    smooth(voxels, std::max(1, int(std::lround(SmoothRadius / pitch))));
    double          lowered = 0.;
    StackLayerField levels  = stack_levels(object, voxels, grid, P, body, cap, height, lowered);
    BOOST_LOG_TRIVIAL(info) << "Stress layers " << object.model_object()->name << ": " << stress.summary.elements << " tets, " << stress.summary.loaded_pct
                            << " % loaded, " << levels.levels() << " levels, slope cap " << Geometry::rad2deg(std::atan(cap)) << " deg, head " << head.id
                            << " lowered levels at most " << lowered << " mm";
    if (why != nullptr && cap < P.cap - 1e-9) {
        std::ostringstream note;
        note << std::fixed << std::setprecision(1) << "Stress-aligned layers tilt at most " << Geometry::rad2deg(std::atan(cap)) << "° to clear "
             << (object.has_support() ? "support" : "other objects or copies") << " between bands";
        *why = note.str();
    }
    return std::make_shared<const StressLayerField>(std::move(levels), P.z0, P.first - P.h, cap, whole, std::move(tets), stress.summary);
}

}
