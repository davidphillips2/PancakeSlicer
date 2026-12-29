#ifndef slic3r_OverhangFade_hpp_
#define slic3r_OverhangFade_hpp_

#include "../AABBTreeLines.hpp"
#include "../Line.hpp"
#include "ExtrusionProcessor.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Slic3r {

class PrintObject;

class OverhangFade
{
    static constexpr double max_piece = 1.;

    struct SlowWalls
    {
        std::vector<Linef> lines;
        std::vector<float> speeds;
    };
    struct ObjectWalls
    {
        SlowWalls                                          current;
        std::vector<float>                                 below_speeds;
        std::optional<AABBTreeLines::LinesDistancer<Linef>> below;
        const void                                        *recorded_copy = nullptr;
    };

    std::unordered_map<const PrintObject *, ObjectWalls> m_objects;
    ObjectWalls                                         *m_walls  = nullptr;
    bool                                                 m_record = false;

public:
    void next_layer(const PrintObject *object)
    {
        ObjectWalls &walls  = m_objects[object];
        walls.recorded_copy = nullptr;
        walls.below_speeds  = std::move(walls.current.speeds);
        walls.below.reset();
        if (!walls.current.lines.empty())
            walls.below.emplace(std::move(walls.current.lines));
        walls.current = {};
    }

    void set_copy(const PrintObject *object, const void *copy)
    {
        m_walls = &m_objects[object];
        if (m_walls->recorded_copy == nullptr)
            m_walls->recorded_copy = copy;
        m_record = m_walls->recorded_copy == copy;
    }

    void apply(std::vector<ProcessedPoint> &points, float full_speed, float width, float ratio, bool external)
    {
        if (m_walls == nullptr || points.size() < 2)
            return;
        if (external && m_walls->below)
            this->limit(points, 0.75 * width, ratio);
        if (m_record)
            for (size_t i = 0; i + 1 < points.size(); ++i)
                if (points[i].speed * ratio < full_speed)
                    this->record(points[i].p, points[i + 1].p, points[i].speed);
    }

private:
    void record(const Point3 &from, const Point3 &to, float speed)
    {
        m_walls->current.lines.emplace_back(unscaled(from.to_point()), unscaled(to.to_point()));
        m_walls->current.speeds.emplace_back(speed);
    }

    void limit(std::vector<ProcessedPoint> &points, double reach, float ratio) const
    {
        std::vector<ProcessedPoint> out;
        out.reserve(points.size());
        for (size_t i = 0; i + 1 < points.size(); ++i) {
            const Vec3d  from   = points[i].p.cast<double>();
            const Vec3d  step   = points[i + 1].p.cast<double>() - from;
            const double length = unscaled<double>(step.head<2>().norm());
            auto below = [this, &from, &step](double t) {
                const Vec2d position = (from + t * step).head<2>() * SCALING_FACTOR;
                auto [distance, line, nearest] = m_walls->below->distance_from_lines_extra<false>(position);
                return std::make_pair(double(distance), m_walls->below_speeds[line]);
            };
            if (below(0.5).first > 0.5 * length + reach) {
                out.emplace_back(points[i]);
                continue;
            }
            const int pieces = std::max(1, int(std::ceil(length / max_piece)));
            for (int k = 0; k < pieces; ++k) {
                const auto [distance, speed] = below((k + 0.5) / pieces);
                const float limited          = distance <= reach ? std::min(points[i].speed, std::round(speed * ratio)) : points[i].speed;
                if (k > 0 && std::abs(limited - out.back().speed) <= 1.f)
                    continue;
                out.emplace_back(ProcessedPoint{k == 0 ? points[i].p : Point3((from + step * k / pieces).cast<coord_t>()), limited, points[i].overlap});
            }
        }
        out.emplace_back(points.back());
        points = std::move(out);
    }
};

}

#endif
