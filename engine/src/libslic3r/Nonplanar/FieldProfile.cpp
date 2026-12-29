#include "FieldProfile.hpp"
#include "NpField.hpp"
#include "Research.hpp"
#include "libslic3r/libslic3r.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace Slic3r::Nonplanar {

bool smooth_layers()
{
    static const bool on = [] { const char *v = research_switch("NP_SMOOTH_LAYERS"); return v == nullptr || *v != '0'; }();
    return on;
}

double in_plane_spread(const NpField &f)
{
    double spread = 0.;
    for (size_t k = 0; k < f.dims[2]; ++k) {
        double lo = std::numeric_limits<double>::infinity(), hi = -lo;
        for (size_t i = 0; i < f.dims[0]; ++i)
            for (size_t j = 0; j < f.dims[1]; ++j)
                lo = std::min(lo, double(f.phi[f.index(i, j, k)])), hi = std::max(hi, double(f.phi[f.index(i, j, k)]));
        spread = std::max(spread, 0.5 * (hi - lo));
    }
    return spread;
}

static std::vector<double> tops_profile(const std::vector<double> &tops)
{
    std::vector<double> out { 0., tops.front() };
    for (size_t j = 1; j < tops.size(); ++j) {
        const double below = tops[j - 1], h = tops[j] - below;
        out.insert(out.end(), { below, h, tops[j] - 1e-4, h });
    }
    out.insert(out.end(), { tops.back(), out.back() });
    return out;
}

std::vector<double> layer_profile(const NpField &f, double first_layer, double top, double min_h, double max_h,
                                  const std::vector<std::pair<double, double>> &planar_bands, double planar_h)
{
    if (!f.layer_tops.empty())
        return tops_profile(f.layer_tops);
    std::vector<double> z(f.dims[2]), phi(f.dims[2]);
    for (size_t k = 0; k < f.dims[2]; ++k) {
        double sum = 0.;
        for (size_t i = 0; i < f.dims[0]; ++i)
            for (size_t j = 0; j < f.dims[1]; ++j)
                sum += f.phi[f.index(i, j, k)];
        z[k]   = f.node(0, 0, k).z();
        phi[k] = sum / double(f.dims[0] * f.dims[1]);
    }
    auto inverse = [&](double level) {
        for (size_t k = 1; k < z.size(); ++k)
            if (phi[k] >= level)
                return z[k - 1] + (z[k] - z[k - 1]) * (level - phi[k - 1]) / std::max(phi[k] - phi[k - 1], 1e-12);
        return z.back() + (level - phi.back());
    };
    std::vector<double> out { 0., first_layer };
    double              below = first_layer;
    for (int j = 1; below < top - 1e-6; ++j) {
        double h = std::clamp(inverse(first_layer + j * f.h) - below, min_h, max_h);
        if (planar_h > 0. && std::any_of(planar_bands.begin(), planar_bands.end(),
                                         [&](const auto &b) { return below + h > b.first && below < b.second; })) {
            const double next = first_layer + std::ceil((below + min_h - first_layer) / planar_h - 1e-6) * planar_h;
            h = std::min(next - below, max_h);
            while (inverse(first_layer + (j + 1) * f.h) < below + h + min_h)
                ++j;
        }
        if (const double rest = top - below; rest - h < std::max(min_h, 0.5 * f.h))
            h = rest <= max_h ? rest : 0.5 * rest;
        if (smooth_layers() && planar_h <= 0.) {
            const double rest = top - below, h0 = std::clamp(inverse(first_layer + j * f.h) - below, min_h, max_h);
            if (rest < TopSpreadLayers * h0 && rest > h0 + 1e-6) {
                size_t parts = size_t(std::ceil(rest / h0 - 1e-9));
                while (parts > 1 && rest / double(parts) < min_h)
                    --parts;
                h = std::min(rest / double(std::max<size_t>(parts, 1)), max_h);
            }
        }
        out.insert(out.end(), { below, h, std::min(below + h, top) - 1e-4, h });
        below += h;
    }
    out.insert(out.end(), { top, out.back() });
    return out;
}

std::vector<std::pair<double, double>> supported_underside_bands(const indexed_triangle_set &mesh, int threshold_deg, double band)
{
    const double cos_s = std::cos(double(threshold_deg) * M_PI / 180.);
    float        bed   = std::numeric_limits<float>::max();
    for (const stl_vertex &v : mesh.vertices)
        bed = std::min(bed, v.z());
    std::vector<std::pair<double, double>> bands;
    for (const stl_triangle_vertex_indices &t : mesh.indices) {
        const Vec3d a = mesh.vertices[t[0]].cast<double>(), b = mesh.vertices[t[1]].cast<double>(), c = mesh.vertices[t[2]].cast<double>();
        const Vec3d n = (b - a).cross(c - a);
        const double lo = std::min({ a.z(), b.z(), c.z() }), hi = std::max({ a.z(), b.z(), c.z() });
        if (n.norm() > 1e-9 && -n.z() >= cos_s * n.norm() && lo > double(bed) + EPSILON)
            bands.emplace_back(lo - band, hi + band);
    }
    std::sort(bands.begin(), bands.end());
    std::vector<std::pair<double, double>> merged;
    for (const auto &b : bands)
        if (!merged.empty() && b.first <= merged.back().second)
            merged.back().second = std::max(merged.back().second, b.second);
        else
            merged.push_back(b);
    return merged;
}

}
