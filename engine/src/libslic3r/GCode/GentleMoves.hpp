#pragma once

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace Slic3r {

class PrintConfig;

class GentleMoves
{
public:
    explicit GentleMoves(const PrintConfig &config);

    void        follow(const std::string &gcode);
    std::string soften(const std::string &slowed, const std::function<std::string(double)> &with_share_of_time);

private:
    struct Move
    {
        double                length;
        double                speed;
        double                acceleration;
        double                jerk;
        std::array<double, 3> from;
        std::array<double, 3> to;
        bool                  stop;
    };
    struct State
    {
        std::array<double, 3> pos{};
        double                speed       = 0.;
        double                print       = 0.;
        double                travel      = 0.;
        double                to_decel    = 0.;
        double                jerk        = 9.;
        bool                  separate    = false;
    };

    static std::vector<Move> parse(const std::string &gcode, State &state);
    double                   duration(const std::vector<Move> &moves, double scale) const;
    std::string              acceleration(const State &state, double scale) const;

    State  m_state;
    bool   m_klipper;
    double m_max_z_acceleration;
    double m_junction_deviation = 0.;
};

} // namespace Slic3r
