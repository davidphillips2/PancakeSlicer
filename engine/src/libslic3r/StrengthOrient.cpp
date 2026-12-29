#include "StrengthOrient.hpp"

#include "Orient.hpp"
#include "TriangleMesh.hpp"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <tuple>
#include <utility>

namespace Slic3r {

namespace {

constexpr double LayerPull   = 0.5;
constexpr double LayerSlide  = 0.5;
constexpr double PeakShare   = 0.02;
constexpr double CloseEnough = 0.92;
constexpr double WorthMoving = 0.1;
constexpr double LeastBed    = 10.;

double peak_mean(std::vector<std::pair<double, float>> &use)
{
    double total = 0.;
    for (const auto &[value, weight] : use)
        total += weight;
    std::sort(use.begin(), use.end(), std::greater<>());
    double sum = 0., taken = 0.;
    for (const auto &[value, weight] : use) {
        const double part = std::min(double(weight), PeakShare * total - taken);
        if (part <= 0.)
            break;
        sum += part * value, taken += part;
    }
    return taken > 0. ? sum / taken : 0.;
}

}

double layer_strength(const FlexSamples &samples, const Vec3d &up, double *pull)
{
    const size_t                           count = samples.weight.size(), cases = size_t(samples.cases);
    std::vector<std::pair<double, float>> solid(count), layered(count), apart(count);
    const Vec3d                            n = up.normalized();
    for (size_t i = 0; i < count; ++i) {
        double body = 0., layer = 0., open = 0.;
        for (size_t k = 0; k < cases; ++k) {
            const FlexTensor &s = samples.stress[i * cases + k];
            const Vec3d       t(s[0] * n.x() + s[5] * n.y() + s[4] * n.z(), s[5] * n.x() + s[1] * n.y() + s[3] * n.z(), s[4] * n.x() + s[3] * n.y() + s[2] * n.z());
            const double      normal = t.dot(n), slide = (t - normal * n).squaredNorm();
            const double      tension = samples.both_ways ? std::abs(normal) : std::max(0., normal);
            body += 0.5 * (sqr(double(s[0]) - s[1]) + sqr(double(s[1]) - s[2]) + sqr(double(s[2]) - s[0])) + 3. * (sqr(double(s[3])) + sqr(double(s[4])) + sqr(double(s[5])));
            layer += sqr(tension / LayerPull) + slide / sqr(LayerSlide);
            open += sqr(tension);
        }
        solid[i]   = { std::sqrt(body), samples.weight[i] };
        layered[i] = { std::sqrt(std::max(body, layer)), samples.weight[i] };
        apart[i]   = { std::sqrt(open), samples.weight[i] };
    }
    const double whole = peak_mean(solid), split = peak_mean(layered);
    if (pull != nullptr)
        *pull = whole > 0. ? peak_mean(apart) / whole : 0.;
    return split > 0. ? std::min(1., whole / split) : 1.;
}

std::vector<StrengthPose> rank_for_strength(const TriangleMesh &mesh, const Matrix3d &turn, const FlexSamples &samples, double overhang_angle)
{
    const std::vector<orientation::CandidateScore> sides = orientation::score_candidates(mesh, overhang_angle);
    std::vector<StrengthPose>                      out(sides.size());
    tbb::parallel_for(tbb::blocked_range<size_t>(0, sides.size(), 1), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t i = range.begin(); i < range.end(); ++i) {
            const orientation::CandidateScore &side = sides[i];
            StrengthPose                      &pose = out[i];
            pose.up           = side.up;
            pose.current      = side.original;
            pose.steady       = side.stable && side.bottom_area >= LeastBed;
            pose.strength     = layer_strength(samples, turn.transpose() * side.up, &pose.pull);
            pose.cost         = side.unprintability;
            pose.support_area = side.support_area;
            pose.bed_area     = side.bottom_area;
            pose.height       = side.size.z();
        }
    });
    if (std::none_of(out.begin(), out.end(), [](const StrengthPose &pose) { return pose.steady; }))
        for (StrengthPose &pose : out)
            pose.steady = true;
    double most = 0.;
    for (const StrengthPose &pose : out)
        if (pose.steady)
            most = std::max(most, pose.strength);
    size_t best = out.size();
    for (size_t i = 0; i < out.size(); ++i)
        if (out[i].steady && out[i].strength >= CloseEnough * most && (best == out.size() || out[i].cost < out[best].cost))
            best = i;
    for (size_t i = 0; i < out.size(); ++i)
        if (out[i].current && out[i].steady && out[i].strength >= CloseEnough * most && out[i].cost <= out[best].cost + WorthMoving)
            best = i;
    if (best < out.size()) {
        out[best].best = true;
        std::stable_sort(out.begin(), out.end(), [](const StrengthPose &a, const StrengthPose &b) {
            return std::make_tuple(!a.best, !a.steady, -a.strength, a.cost) < std::make_tuple(!b.best, !b.steady, -b.strength, b.cost);
        });
    }
    return out;
}

}
