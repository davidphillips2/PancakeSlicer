#include "WaveVase.hpp"

#include "ConformalShells.hpp"
#include "HeadEnvelope.hpp"
#include "Wave.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Slic3r::Nonplanar {

namespace {

constexpr double NodeStep      = 0.6;
constexpr double NodeMin       = 0.08;
constexpr int    NodesPerWave  = 24;
constexpr double ThicknessLow  = 0.5;
constexpr double ThicknessHigh = 1.5;
constexpr double MinAmplitude  = 0.05;
constexpr double NearReach     = 2.6;
constexpr double NearStep      = 0.1;
constexpr double FarStep       = 1.;
constexpr int    CheckedTurns  = 16;

double bead_area(double height, double width) { return height * (width - height * (1. - PI / 4.)); }

const ExtrusionLoop *only_loop(const Layer &layer)
{
    const ExtrusionEntity *found = nullptr;
    for (const LayerRegion *region : layer.regions()) {
        if (region->fills.items_count() > 0)
            return nullptr;
        const ExtrusionEntityCollection flat = region->perimeters.flatten();
        if (flat.entities.empty())
            continue;
        if (found != nullptr || flat.entities.size() > 1 || region->perimeters.items_count() > 1)
            return nullptr;
        const ExtrusionEntity *entity = region->perimeters.entities.front();
        while (const auto *nested = dynamic_cast<const ExtrusionEntityCollection *>(entity))
            entity = nested->entities.front();
        found = entity;
    }
    return dynamic_cast<const ExtrusionLoop *>(found);
}

Vec2d nearest(const std::vector<Vec2d> &ring, const Vec2d &p, size_t &segment)
{
    Vec2d  best      = ring.front();
    double best_dist = std::numeric_limits<double>::max();
    for (size_t i = 0; i < ring.size(); ++i) {
        const Vec2d &a = ring[i], ab = ring[(i + 1) % ring.size()] - a;
        const Vec2d  q = a + ab * std::clamp((p - a).dot(ab) / std::max(ab.squaredNorm(), 1e-12), 0., 1.);
        if (const double d = (q - p).squaredNorm(); d < best_dist) {
            best_dist = d;
            best      = q;
            segment   = i;
        }
    }
    return best;
}

}

bool WaveVase::requested(const PrintObject &object)
{
    const PrintConfig &config = object.print()->config();
    return config.spiral_mode.value && config.vase_rim_waves.value > 0 && config.vase_rim_height.value > 0.;
}

Vec2d WaveVase::Loop::point(double s) const
{
    s -= std::floor(s);
    const size_t i = std::clamp<size_t>(std::upper_bound(at.begin(), at.end(), s) - at.begin(), 1, at.size() - 1);
    return points[i - 1] + (points[i] - points[i - 1]) * ((s - at[i - 1]) / std::max(at[i] - at[i - 1], 1e-12));
}

double WaveVase::height_at(double s, double u, double amplitude) const
{
    const double r = std::clamp((u - m_base) / (this->top_z() - m_base), 0., 1.);
    return m_base + r * (this->top_z() - amplitude - m_base) + amplitude * r * r * (3. - 2. * r) * std::cos(2. * PI * m_waves * s + m_twist * r);
}

Vec2d WaveVase::point_at(double s, double z, double height) const
{
    const double q     = z - 0.5 * height;
    const auto   upper = std::upper_bound(m_loops.begin(), m_loops.end(), q, [](double v, const Loop &loop) { return v < loop.slice_z; });
    if (upper == m_loops.begin())
        return m_loops.front().point(s);
    if (upper == m_loops.end())
        return m_loops.back().point(s);
    const Loop  &lower = *std::prev(upper);
    const double t     = (q - lower.slice_z) / (upper->slice_z - lower.slice_z);
    return (1. - t) * lower.point(s) + t * upper->point(s);
}

double WaveVase::below(size_t i, double f) const
{
    return i == 0 ? m_base : m_loops[i].print_z - m_loops[i].height - (1. - f) * m_loops[i - 1].height;
}

double WaveVase::start_at(const Vec2d &point) const
{
    const Loop        &loop = m_loops.front();
    std::vector<Vec2d> ring(loop.points.begin(), loop.points.end() - 1);
    size_t             segment = 0;
    const Vec2d        q       = nearest(ring, point, segment);
    return loop.at[segment] + (q - ring[segment]).norm() / loop.length;
}

WaveTurn WaveVase::walk(size_t i, double start, bool rim, double end_flow) const
{
    const Loop         &loop = m_loops[i];
    std::vector<double> corners { 0. };
    std::vector<double> shifted;
    for (size_t k = 0; k + 1 < loop.at.size(); ++k)
        shifted.emplace_back(loop.at[k] - start - std::floor(loop.at[k] - start));
    std::sort(shifted.begin(), shifted.end());
    for (const double f : shifted)
        if (f - corners.back() > NodeMin / loop.length && 1. - f > NodeMin / loop.length)
            corners.emplace_back(f);
    corners.emplace_back(1.);

    const double step = std::min(NodeStep / loop.length, 1. / (NodesPerWave * m_waves));
    WaveTurn     turn;
    auto         add = [&](double f) {
        const double s      = start + f;
        const double u      = rim ? loop.print_z : loop.print_z - (1. - f) * loop.height;
        const double z      = this->height_at(s, u, m_amplitude);
        const double under  = rim ? this->height_at(s, loop.print_z - (1. - f) * loop.height, m_amplitude) :
                              i == 0 ? m_base : this->height_at(s, this->below(i, f), m_amplitude);
        const double thick  = std::max(0., z - under);
        const double eps    = 1e-4;
        const double rise   = (this->height_at(s + eps, u, m_amplitude) - this->height_at(s - eps, u, m_amplitude)) / (2. * eps * loop.length);
        const double slope  = 1. / std::sqrt(1. + rise * rise);
        double       flow   = bead_area(thick * slope, m_width) / slope / bead_area(loop.height, m_width);
        if (rim)
            flow = std::max(flow, end_flow + (1. - f) * (1. - end_flow));
        else if (i == 0)
            flow = std::max(flow, end_flow + f * (1. - end_flow));
        const Vec2d xy = this->point_at(s, z, loop.height);
        const double lift = rim ? std::max(0., m_flat * std::abs(rise) - thick) : 0.;
        turn.nodes.push_back({ Vec3d(xy.x(), xy.y(), z + lift), f, flow, thick * slope });
        turn.max_rise = std::max(turn.max_rise, std::abs(rise));
        turn.max_flow = std::max(turn.max_flow, flow);
    };
    add(0.);
    for (size_t k = 1; k < corners.size(); ++k) {
        const double span = corners[k] - corners[k - 1];
        const int    n    = std::max(1, int(std::ceil(span / step - 1e-9)));
        for (int j = 1; j <= n; ++j)
            add(corners[k - 1] + span * j / n);
    }
    return turn;
}

WaveTurn WaveVase::turn(size_t layer, double start, double start_flow) const { return this->walk(layer - m_first, start, false, start_flow); }

WaveTurn WaveVase::rim(double start, double finish_flow) const { return this->walk(m_loops.size() - 1, start, true, finish_flow); }

bool WaveVase::fits(double amplitude) const
{
    const int samples = NodesPerWave * m_waves;
    for (size_t i = 1; i < m_loops.size(); ++i)
        for (int k = 0; k < samples; ++k) {
            const Loop  &loop  = m_loops[i];
            const double f     = double(k) / samples;
            const double u     = loop.print_z - (1. - f) * loop.height;
            const double thick = this->height_at(f, u, amplitude) - this->height_at(f, this->below(i, f), amplitude);
            const double rise  = (this->height_at(f + 1e-4, u, amplitude) - this->height_at(f - 1e-4, u, amplitude)) / (2e-4 * loop.length);
            if (thick / std::sqrt(1. + rise * rise) < ThicknessLow * loop.height - EPSILON || thick > ThicknessHigh * loop.height + EPSILON ||
                thick > std::max(m_max_height, loop.height) + EPSILON)
                return false;
        }

    auto struck = [this](const Vec3d &tip, const Vec3d &bead, double grow) {
        const Vec3d d = bead - tip;
        for (const Box &box : m_head)
            if (d.z() > box.floor + 1e-6 && (box.infinite_x || (d.x() > box.min.x() - grow && d.x() < box.max.x() + grow)) &&
                (box.infinite_y || (d.y() > box.min.y() - grow && d.y() < box.max.y() + grow)))
                return true;
        return false;
    };
    const size_t stride = std::max<size_t>(1, m_loops.size() / CheckedTurns);
    for (size_t back = 0; back + 1 < m_loops.size(); back += stride) {
        const size_t i    = m_loops.size() - 1 - back;
        const Loop  &loop = m_loops[i];
        auto at = [&](double s, double u) {
            const double z  = this->height_at(s, u, amplitude);
            const Vec2d  xy = this->point_at(s, z, loop.height);
            return Vec3d(xy.x(), xy.y(), z);
        };
        const int          far_count = std::max(8, int(std::ceil(loop.length / FarStep)));
        std::vector<Vec3d> upper, lower;
        for (int k = 0; k < far_count; ++k) {
            const double s = double(k) / far_count;
            upper.emplace_back(at(s, loop.print_z));
            lower.emplace_back(at(s, loop.print_z - loop.height));
        }
        for (int k = 0; k < samples; ++k) {
            const double s   = double(k) / samples;
            const Vec3d  tip = at(s, loop.print_z);
            for (double d = NearStep; d < NearReach; d += NearStep) {
                const double ds = d / loop.length;
                if (struck(tip, at(s + ds, loop.print_z - (1. - ds) * loop.height), 0.))
                    return false;
                if (d > 2. * m_flat && struck(tip, at(s - ds, loop.print_z - ds * loop.height), 0.))
                    return false;
            }
            for (int j = 0; j < far_count; ++j) {
                double ds = double(j) / far_count - s;
                ds -= std::round(ds);
                if (std::abs(ds) * loop.length >= NearReach && struck(tip, ds < 0. || back == 0 ? upper[j] : lower[j], 0.5 * m_width))
                    return false;
            }
        }
    }
    return true;
}

std::shared_ptr<const WaveVase> WaveVase::build(const PrintObject &object, size_t first_layer, std::string &why)
{
    const PrintConfig &config = object.print()->config();
    if (config.belt_printer.value || config.nonplanar_kinematics.value != RotaryLayout::None) {
        why = "needs a fixed 3-axis printer";
        return nullptr;
    }
    if (!config.use_relative_e_distances.value) {
        why = "needs relative extrusion distances";
        return nullptr;
    }
    if (!object.conformal().patches.empty() || wave_enabled(object)) {
        why = "turn off curved layers";
        return nullptr;
    }

    auto vase     = std::make_shared<WaveVase>();
    vase->m_first = first_layer;
    vase->m_waves = config.vase_rim_waves.value;
    vase->m_twist = Geometry::deg2rad(config.vase_rim_twist.value);
    const bool clockwise = object.printing_region(0).config().wall_direction.value != WallDirection::CounterClockwise;
    for (const Layer *layer : object.layers()) {
        if (layer->id() < first_layer)
            continue;
        const ExtrusionLoop *source = only_loop(*layer);
        if (source == nullptr || source->paths.empty()) {
            why = "needs one closed wall per layer (layer " + std::to_string(layer->id() + 1) + " breaks it)";
            return nullptr;
        }
        Polygon polygon = source->polygon();
        clockwise ? polygon.make_clockwise() : polygon.make_counter_clockwise();
        Loop loop;
        for (const Point &p : polygon.points)
            if (const Vec2d v = unscale(p); loop.points.empty() || (v - loop.points.back()).norm() > 1e-3)
                loop.points.emplace_back(v);
        if (loop.points.size() < 3) {
            why = "needs one closed wall per layer";
            return nullptr;
        }
        loop.print_z = layer->print_z;
        loop.height  = layer->height;
        loop.slice_z = layer->print_z - 0.5 * layer->height;
        if (vase->m_loops.empty()) {
            vase->m_base  = layer->print_z - layer->height;
            vase->m_width = source->paths.front().width;
        }
        vase->m_loops.emplace_back(std::move(loop));
    }
    if (vase->m_loops.size() < 4) {
        why = "wall is too short for waves";
        return nullptr;
    }

    const std::vector<Vec2d> &top     = vase->m_loops.back().points;
    size_t                    longest = 0;
    auto edge = [&top](size_t i) -> Vec2d { return top[(i + 1) % top.size()] - top[i]; };
    for (size_t i = 1; i < top.size(); ++i)
        if (edge(i).squaredNorm() > edge(longest).squaredNorm())
            longest = i;
    Vec2d origin = top[longest] + 0.5 * edge(longest);
    for (auto loop = vase->m_loops.rbegin(); loop != vase->m_loops.rend(); ++loop) {
        size_t segment = 0;
        origin         = nearest(loop->points, origin, segment);
        std::vector<Vec2d> ring { origin };
        for (size_t k = 1; k <= loop->points.size(); ++k)
            if (const Vec2d &p = loop->points[(segment + k) % loop->points.size()]; (p - ring.back()).norm() > 1e-3)
                ring.emplace_back(p);
        if ((ring.back() - origin).norm() < 1e-3)
            ring.pop_back();
        ring.emplace_back(origin);
        loop->at.assign(1, 0.);
        for (size_t k = 1; k < ring.size(); ++k)
            loop->at.emplace_back(loop->at.back() + (ring[k] - ring[k - 1]).norm());
        loop->length = loop->at.back();
        for (double &at : loop->at)
            at /= loop->length;
        loop->at.back() = 1.;
        loop->points    = std::move(ring);
    }

    const size_t extruder = size_t(std::max(0, object.printing_region(0).config().outer_wall_filament_id.value - 1));
    const double nozzle   = config.nozzle_diameter.get_at(object.print()->get_extruder_id(extruder));
    vase->m_max_height    = config.max_layer_height.get_at(object.print()->get_extruder_id(extruder));
    if (vase->m_max_height <= 0.)
        vase->m_max_height = 0.75 * nozzle;
    const HeadEnvelope head = resolve_head_envelope(config);
    vase->m_flat            = head.tip_flat_radius;
    for (const HeadBox &box : head.boxes) {
        const double radius = box.min.head<2>().cwiseAbs().cwiseMax(box.max.head<2>().cwiseAbs()).norm();
        const bool   nozzle_box = box.nozzle || (box.min.z() == 0. && radius <= head.tip_allowance.radius);
        const Vec2d  grow = Vec2d::Constant(nozzle_box ? 0. : head.lateral_margin);
        vase->m_head.push_back({ box.min.head<2>() - grow, box.max.head<2>() + grow, box.min.z() - (nozzle_box ? 0. : head.margin),
                                 box.infinite_x, box.infinite_y });
    }

    const double wanted = std::min(0.5 * config.vase_rim_height.value, 0.25 * (vase->top_z() - vase->m_base));
    if (vase->fits(wanted))
        vase->m_amplitude = wanted;
    else {
        double low = 0., high = wanted;
        for (int pass = 0; pass < 12; ++pass) {
            const double mid = 0.5 * (low + high);
            (vase->fits(mid) ? low : high) = mid;
        }
        vase->m_amplitude = 0.98 * low;
    }
    if (vase->m_amplitude < MinAmplitude) {
        why = "not enough head clearance on this shape";
        return nullptr;
    }
    return vase;
}

}
