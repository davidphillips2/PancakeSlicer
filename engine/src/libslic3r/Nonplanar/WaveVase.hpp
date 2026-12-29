#pragma once
#include "libslic3r/Point.hpp"
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace Slic3r { class PrintObject; }

namespace Slic3r::Nonplanar {

struct WaveNode
{
    Vec3d  pos { Vec3d::Zero() };
    double along  = 0.;
    double flow   = 0.;
    double height = 0.;
};

struct WaveTurn
{
    std::vector<WaveNode> nodes;
    double                max_rise = 0.;
    double                max_flow = 0.;
};

class WaveVase
{
public:
    static bool requested(const PrintObject &object);
    static std::shared_ptr<const WaveVase> build(const PrintObject &object, size_t first_layer, std::string &why);

    double   start_at(const Vec2d &point) const;
    WaveTurn turn(size_t layer, double start, double start_flow) const;
    WaveTurn rim(double start, double finish_flow) const;
    size_t   first_layer() const { return m_first; }
    size_t   last_layer() const { return m_first + m_loops.size() - 1; }
    double   base_z() const { return m_base; }
    double   first_print_z() const { return m_loops.front().print_z; }
    double   top_z() const { return m_loops.back().print_z; }
    double   rim_height() const { return 2. * m_amplitude; }

private:
    struct Loop
    {
        std::vector<Vec2d>  points;
        std::vector<double> at;
        double              length = 0., print_z = 0., slice_z = 0., height = 0.;
        Vec2d point(double s) const;
    };
    double   height_at(double s, double u, double amplitude) const;
    Vec2d    point_at(double s, double z, double height) const;
    double   below(size_t i, double f) const;
    WaveTurn walk(size_t i, double start, bool rim, double end_flow) const;
    bool     fits(double amplitude) const;

    std::vector<Loop> m_loops;
    size_t            m_first = 0;
    int               m_waves = 0;
    double            m_twist = 0., m_amplitude = 0., m_base = 0., m_width = 0., m_max_height = 0.;
    struct Box { Vec2d min, max; double floor; bool infinite_x, infinite_y; };
    std::vector<Box>  m_head;
    double            m_flat = 0.;
};

}
